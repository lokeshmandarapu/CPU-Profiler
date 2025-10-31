#ifndef __PERFTOP_H__
#define __PERFTOP_H__

#include <linux/types.h>
#include <linux/rbtree.h>
#include <linux/seq_file.h>

/* Hash table size (2^10 = 1024) for PID -> perftop_entry mapping */
#define TSC_HASH_BITS 10
#define TSC_HASH_SIZE (1 << TSC_HASH_BITS)

/* Data structure for tracking a task's CPU time */
struct perftop_entry {
    pid_t               pid;        
    u64                 total_time; 
    u64                 start_tsc;  
    struct rb_node      rb_node;    
    struct hlist_node   hash_node;  
};

/* Kretprobe entry context to pass data from entry to return handler */
struct perftop_ctx {
    pid_t prev_pid; 
};

/* Max instances of pick_next_task_fair to probe concurrently (for kretprobe) */
#define PERFTOP_KRET_MAXACTIVE  64

/* no.of tasks(top) to display */
#define PERFTOP_MAX_TOP  10

#endif
