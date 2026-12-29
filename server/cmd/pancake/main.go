package main

import (
	"os"
	"runtime/debug"

	"github.com/OrcaSlicer/OrcaSlicer/server/cli"
)

var version string

func main() {
	if version == "" {
		version = "dev"
		if info, ok := debug.ReadBuildInfo(); ok {
			for _, setting := range info.Settings {
				if setting.Key == "vcs.revision" && len(setting.Value) >= 12 {
					version = setting.Value[:12]
				}
			}
		}
	}
	os.Exit(cli.Main(cli.Host{Name: "pancake", Version: version}, os.Args[1:]))
}
