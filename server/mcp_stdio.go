package main

import (
	"cmp"
	"flag"
	"os"
)

func cliMCP(args []string) error {
	flags := flag.NewFlagSet("mcp", flag.ContinueOnError)
	serverURL := flags.String("url", "", "PancakeSlicer server URL")
	token := flags.String("token", "", "bearer token")
	local := flags.Bool("local", false, "run an embedded local server for this MCP session")
	data := flags.String("data-dir", env("ORCA_WEB_DATA_DIR", "data"), "data directory for --local")
	tool := flags.String("tool", env("ORCA_WEB_TOOL", "build-nogui/tests/fff_print/nonplanar_slice_tool"), "engine binary for --local")
	resources := flags.String("resources", env("ORCA_WEB_RESOURCES", "resources"), "resource directory for --local")
	if err := flags.Parse(args); err != nil {
		return err
	}
	if flags.NArg() > 0 {
		return usage("mcp doesn't take positional arguments")
	}
	endpoint := func() mcpEndpoint {
		base, secret := resolveEndpoint(cmp.Or(*serverURL, globalURL), cmp.Or(*token, globalToken))
		return mcpEndpoint{url: base, token: secret}
	}
	if *local {
		c := newClientWith("", "", true)
		stop, err := c.startLocal(*data, *tool, *resources)
		if err != nil {
			return err
		}
		defer stop()
		endpoint = func() mcpEndpoint { return mcpEndpoint{url: c.base, token: c.token} }
	}
	return (&mcpServer{endpoint: endpoint}).serve(os.Stdin, os.Stdout)
}
