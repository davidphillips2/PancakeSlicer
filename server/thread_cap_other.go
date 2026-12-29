//go:build !linux

package main

const threadCapSupported = false

func withThreads(_ int, start func() error) error { return start() }
