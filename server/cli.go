package main

import (
	"cmp"
	"context"
	"flag"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/cli"
)

var cliHelp = cli.Help("pancakeslicer")

type cliError = cli.Error

type client struct {
	base, token string
	http        *http.Client
	ctx         context.Context
	json        bool
	headers     map[string]string
}

type rawBody struct {
	contentType string
	io.Reader
}

var globalURL, globalToken string

func runCLI(args []string) int {
	_, version := buildVersion()
	return cli.Main(cli.Host{Name: "pancakeslicer", Version: version, Local: cliLocal, MCP: func(url, token string, args []string) error {
		globalURL, globalToken = url, token
		return cliMCP(args)
	}}, args)
}

func usage(format string, a ...any) error {
	return &cliError{Exit: cli.ExitUsage, Code: "usage", Message: fmt.Sprintf(format, a...)}
}

func apiCLIPath(path string) string { return cli.APIPath(path) }

func resolveEndpoint(explicitURL, explicitToken string) (string, string) {
	e := cli.Resolve(explicitURL, explicitToken)
	return e.URL, e.Token
}

func newClientWith(baseURL, token string, asJSON bool) *client {
	e := cli.Resolve(cmp.Or(baseURL, globalURL), cmp.Or(token, globalToken))
	return &client{base: e.URL, token: e.Token, headers: e.Headers, http: cli.NewClient(e).HTTP, ctx: context.Background(), json: asJSON}
}

func (c *client) api() *cli.Client {
	return &cli.Client{Endpoint: cli.Endpoint{URL: c.base, Token: c.token, Headers: c.headers}, HTTP: c.http, Ctx: c.ctx}
}

func (c *client) withTimeout(d time.Duration) context.CancelFunc {
	ctx, cancel := context.WithTimeout(context.Background(), d)
	c.ctx = ctx
	return cancel
}

func (c *client) do(method, path string, body any, headers map[string]string, out any) (*http.Response, error) {
	if raw, ok := body.(rawBody); ok {
		body = cli.Body{ContentType: raw.contentType, Reader: raw.Reader}
	}
	return c.api().Do(method, path, body, headers, out)
}

func (c *client) upload(path string) (SpecFile, error) {
	file, err := c.api().Upload(path)
	return SpecFile{Name: file.Name, SHA256: file.SHA256}, err
}

func (c *client) connection(query string) (*cli.Connection, error) {
	return c.api().Connection(query)
}

func (c *client) startLocal(data, tool, resources string) (func(), error) {
	endpoint, stop, err := cliLocal(cli.LocalOptions{Data: data, Tool: tool, Resources: resources})
	c.base, c.token = endpoint.URL, endpoint.Token
	return stop, err
}

func cliLocal(o cli.LocalOptions) (cli.Endpoint, func(), error) {
	jobRoot, err := os.MkdirTemp("", "pancakeslicer-local-*")
	if err != nil {
		return cli.Endpoint{}, nil, err
	}
	args := []string{"--data-dir", cmp.Or(o.Data, env("ORCA_WEB_DATA_DIR", "data")), "--job-root", jobRoot, "--listen", "127.0.0.1:0", "--printer-network", "off", "--release-feed", ""}
	if o.Tool != "" {
		args = append(args, "--tool", o.Tool)
	}
	if o.Resources != "" {
		args = append(args, "--resources", o.Resources)
	}
	if o.LowMemory {
		args = append(args, "--low-memory")
	}
	cfg := parseConfig(flag.NewFlagSet("local", flag.ContinueOnError), args)
	cfg.LocalRun, cfg.BearerToken = true, "pk_local_"+randomText(32)
	jobs, catalog, err := startService(&cfg)
	if err != nil {
		os.RemoveAll(jobRoot)
		return cli.Endpoint{}, nil, err
	}
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		jobs.Shutdown()
		os.RemoveAll(jobRoot)
		return cli.Endpoint{}, nil, err
	}
	handler, _ := NewServer(cfg, jobs, catalog)
	server := &http.Server{Handler: handler, ReadHeaderTimeout: 10 * time.Second}
	go server.Serve(listener)
	return cli.Endpoint{URL: "http://" + listener.Addr().String(), Token: cfg.BearerToken, Source: "local"},
		func() { server.Close(); jobs.Shutdown(); os.RemoveAll(jobRoot) }, nil
}
