package main

import (
	"runtime"
	"sync/atomic"
	"syscall"
	"unsafe"
)

const threadCapSupported = true

type cpuSet [16]uint64

var nextCPU atomic.Uint64

func withThreads(threads int, start func() error) error {
	if threads <= 0 {
		return start()
	}
	runtime.LockOSThread()
	var all, some cpuSet
	if !affinity(syscall.SYS_SCHED_GETAFFINITY, &all) {
		runtime.UnlockOSThread()
		return start()
	}
	var cpus []int
	for cpu := range len(all) * 64 {
		if all[cpu/64]>>(cpu%64)&1 == 1 {
			cpus = append(cpus, cpu)
		}
	}
	if len(cpus) <= threads {
		runtime.UnlockOSThread()
		return start()
	}
	first := nextCPU.Add(uint64(threads)) - uint64(threads)
	for i := range threads {
		cpu := cpus[(first+uint64(i))%uint64(len(cpus))]
		some[cpu/64] |= 1 << (cpu % 64)
	}
	affinity(syscall.SYS_SCHED_SETAFFINITY, &some)
	err := start()
	if affinity(syscall.SYS_SCHED_SETAFFINITY, &all) {
		runtime.UnlockOSThread()
	}
	return err
}

func affinity(call uintptr, set *cpuSet) bool {
	_, _, errno := syscall.RawSyscall(call, 0, unsafe.Sizeof(*set), uintptr(unsafe.Pointer(set)))
	return errno == 0
}
