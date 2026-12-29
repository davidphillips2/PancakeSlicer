package main

import (
	"context"
	"errors"
	"net/url"
)

type bambuConnectDriver struct{ baseDriver }

var errBambuConnect = errors.New("Bambu Connect opens files on this computer instead of over the network.")

func (bambuConnectDriver) capabilities() printerCapabilities {
	return printerCapabilities{label: "Bambu Connect", output: "gcode", external: true, noWebUI: true}
}

func (bambuConnectDriver) address(*connectionEdit, *storedPrinter) (*url.URL, error) {
	return nil, nil
}

func (bambuConnectDriver) validate(p *PrinterConfig, _, _ string) error {
	if p.URL != "" || p.Host != "" || p.TLS != "" {
		return errors.New("Bambu Connect doesn't need an IP address or URL.")
	}
	return nil
}

func (bambuConnectDriver) test(context.Context, *PrinterConfig, string) PrinterTest {
	return PrinterTest{OK: true, Stage: "ok", Message: "Bambu Connect will pop open on this computer when you send!"}
}

func (bambuConnectDriver) status(context.Context, *monitor, string) error { return errBambuConnect }

func (bambuConnectDriver) send(context.Context, *upload) (string, error) {
	return "", errBambuConnect
}
