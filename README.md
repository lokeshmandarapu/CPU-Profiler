# Linux Kernel Profiler Using kretprobes

A lightweight **in-kernel profiler** that hooks into the Linux scheduler to track CPU time per task. Using **kretprobes** on `pick_next_task_fair`, it measures precise execution slices with **TSC counters**, adds usage across tasks, and gives the **Top-10 most CPU-intensive processes** in real time via `/proc/perftop`.

---

## Features
- **Kernel-level profiling** with `kretprobe`  
- Tracks **context switches** and execution time at nanosecond granularity  
- **Hybrid data structures**: hashtable for O(1) PID lookup + RB-tree for top-N ordering  
- Live **Top-10 processes** exposed through `/proc/perftop`  
- Safe in scheduler context (spinlocks with IRQ handling, GFP_ATOMIC allocations)  
- Clean lifecycle: auto-creates/removes proc entry on module load/unload  

---

## Project Structure
```
├── Makefile        # Build, install, uninstall targets
├── perftop.c       # Core kernel module implementation
├── perftop.h       # Constants, structs, and function prototypes
└── README.md       # Project documentation
```

---

## Build & Run

1. **Build the module**
   ```bash
   make
   ```

2. **Insert the module**
   ```bash
   sudo insmod perftop.ko
   ```

3. **Check profiler output**
   ```bash
   cat /proc/perftop
   ```

   Example output:
   ```
   PID        TOTAL_TSC
   1234       105382930
   4567        98438291
   ...
   ```

4. **Remove the module**
   ```bash
   sudo rmmod perftop
   ```

5. **Clean build artifacts**
   ```bash
   make clean
   ```

---

## Implementation Pointers
- **Entry handler**: captures the *previous* task from `regs->si` (x86-64 arg convention).  
- **Return handler**: captures the *next* task from `regs_return_value`.  
- **Context switch detection**: increments counters only if `prev_pid != next_pid` and `prev_pid != 0` (idle excluded).  
- **Time accounting**: `rdtsc` snapshots used to compute elapsed cycles per task.  
- **RB-tree reinsertion**: ensures processes are always ranked correctly by accumulated time.  
- **Procfs interface**: `seq_file` implementation prints top-10 tasks sorted by CPU time.  

---

## Demo Test
Run a CPU stress test (e.g., with [stress-ng](https://man7.org/linux/man-pages/man1/stress-ng.1.html)) and observe `/proc/perftop`:

```bash
stress-ng --cpu 4 --timeout 20s &
cat /proc/perftop
```

You’ll see the stress processes dominating the Top-10 output.

---

## Notes
- Built and tested on **Linux 5.15** (kernel headers required).  
- Uses raw TSC ticks; results are relative, not wall-clock time.  
- Requires root privileges to insert/remove modules.  
- Kernel modules taint the kernel; use in a test VM or non-production environment.  

---

