//go:build !unix

package main

import "io/fs"

func diskSpace(string) (free, total int64, ok bool) { return 0, 0, false }

func linkedFile(fs.FileInfo) (id [2]uint64, linked bool) { return id, false }
