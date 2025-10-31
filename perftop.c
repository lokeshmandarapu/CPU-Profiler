#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/sched.h>
#include <linux/proc_fs.h>
#include <linux/spinlock.h>
#include <linux/slab.h>
#include "perftop.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Gopala krishna Reddy Maguluri");
MODULE_DESCRIPTION("Top 10 tasks by CPU time");


static struct rb_root tasks_tree = RB_ROOT;                   
static struct hlist_head pid_hash[TSC_HASH_SIZE];             
static DEFINE_SPINLOCK(perftop_lock);                        
static struct proc_dir_entry *proc_file;                     


static int perftop_proc_show(struct seq_file *m, void *v);
static int perftop_proc_open(struct inode *inode, struct file *file);


static const struct proc_ops perftop_proc_ops = {
    .proc_open    = perftop_proc_open,
    .proc_read    = seq_read,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
};

/* read the current TSC */
static __always_inline u64 read_tsc(void)
{
    unsigned int lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

/* Hash function for PID */
static inline unsigned long pid_hashfn(pid_t pid)
{
    return (unsigned long)pid & (TSC_HASH_SIZE - 1);
}

/* create/find a perftop_entry for a given PID */
static struct perftop_entry *get_task_entry(pid_t pid, bool create)
{
    unsigned long index = pid_hashfn(pid);
    struct perftop_entry *entry;
    struct hlist_node *node;
    hlist_for_each(node, &pid_hash[index]) {
        entry = hlist_entry(node, struct perftop_entry, hash_node);
        if (entry->pid == pid) {
            return entry;
        }
    }
    if (!create) {
        return NULL;
    }
    /* Allocate a new entry for this PID */
    entry = kmalloc(sizeof(*entry), GFP_ATOMIC);
    if (!entry) {
        return NULL;
    }
    entry->pid = pid;
    entry->total_time = 0;
    entry->start_tsc = 0;
    /* Initialize and insert into hash table */
    INIT_HLIST_NODE(&entry->hash_node);
    hlist_add_head(&entry->hash_node, &pid_hash[index]);
    /* Insert into rbtree (initial total_time = 0) */
    struct rb_node **new = &tasks_tree.rb_node;
    struct rb_node *parent = NULL;
    while (*new) {
        struct perftop_entry *cur = rb_entry(*new, struct perftop_entry, rb_node);
        parent = *new;
        if (entry->total_time < cur->total_time ||
            (entry->total_time == cur->total_time && entry->pid < cur->pid))
            new = &((*new)->rb_left);
        else
            new = &((*new)->rb_right);
    }
    rb_link_node(&entry->rb_node, parent, new);
    rb_insert_color(&entry->rb_node, &tasks_tree);
    return entry;
}

/* Updating the total time and inserting the task into rbtree */
static void insert_task_entry(struct perftop_entry *entry)
{
    struct rb_node **new = &tasks_tree.rb_node;
    struct rb_node *parent = NULL;
    while (*new) {
        struct perftop_entry *cur = rb_entry(*new, struct perftop_entry, rb_node);
        parent = *new;
        if (entry->total_time < cur->total_time ||
            (entry->total_time == cur->total_time && entry->pid < cur->pid))
            new = &((*new)->rb_left);
        else
            new = &((*new)->rb_right);
    }
    rb_link_node(&entry->rb_node, parent, new);
    rb_insert_color(&entry->rb_node, &tasks_tree);
}

/* Kretprobe entry handler: runs when pick_next_task_fair is entered */
static int entry_pick_next_fair(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    struct perftop_ctx *ctx = (struct perftop_ctx *)ri->data;
    ctx->prev_pid = 0;
    if (regs) {
        struct task_struct *prev_task = (struct task_struct *)regs->si;
        if (prev_task) {
            ctx->prev_pid = prev_task->pid;
        }
    }
    return 0;
}

/* Kretprobe return handler: runs when pick_next_task_fair returns */
static int ret_pick_next_fair(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    struct perftop_ctx *ctx = (struct perftop_ctx *)ri->data;
    pid_t prev_pid = ctx->prev_pid;
    struct task_struct *next_task = NULL;
    pid_t next_pid = 0;
    if (regs) {
        next_task = (struct task_struct *) regs_return_value(regs);
        if (next_task)
            next_pid = next_task->pid;
    }

    /* here we check if prev task and next task are diff and if they are different we proceed. */
    if (prev_pid != 0 && prev_pid != next_pid) {
        u64 now = read_tsc();
        unsigned long flags;
        /* Lock the data structures for update */
        spin_lock_irqsave(&perftop_lock, flags);

        /* handling the prev task */
        struct perftop_entry *prev_entry = get_task_entry(prev_pid, false);
        if (prev_entry) {
            u64 start = prev_entry->start_tsc;
            if (start != 0) {
                u64 elapsed = now - start;
                /* remove prev_entry from tree, update total_time, and reinsert */
                rb_erase(&prev_entry->rb_node, &tasks_tree);
                prev_entry->total_time += elapsed;
                prev_entry->start_tsc = 0;
                insert_task_entry(prev_entry);
            }
        }

        /* handling the next task */
        if (next_pid != 0) {
            struct perftop_entry *next_entry = get_task_entry(next_pid, true);
            if (next_entry) {
                next_entry->start_tsc = now;  /* set start timestamp for next task */
            }
        }

        spin_unlock_irqrestore(&perftop_lock, flags);
    }
    return 0;
}

/* Kretprobe structure for pick_next_task_fair */
static struct kretprobe perftop_kretprobe = {
    .kp.symbol_name = "pick_next_task_fair",
    .entry_handler = entry_pick_next_fair,
    .handler = ret_pick_next_fair,
    .data_size = sizeof(struct perftop_ctx),
    .maxactive = PERFTOP_KRET_MAXACTIVE,
};

/* this is to show top 10 tasks (PID and total TSC) in the proc file */
static int perftop_proc_show(struct seq_file *m, void *v)
{
    unsigned long flags;
    spin_lock_irqsave(&perftop_lock, flags);
    /* start from the task with maximum total_time (rightmost node) */
    struct rb_node *node = rb_last(&tasks_tree);
    int count = 0;
    while (node && count < PERFTOP_MAX_TOP) {
        struct perftop_entry *entry = rb_entry(node, struct perftop_entry, rb_node);
        if (entry->pid != 0) {
            seq_printf(m, "%d %llu\n", entry->pid, entry->total_time);
            count++;
        }
        node = rb_prev(node);
    }
    spin_unlock_irqrestore(&perftop_lock, flags);
    return 0;
}

static int perftop_proc_open(struct inode *inode, struct file *file)
{
    return single_open(file, perftop_proc_show, NULL);
}


static int __init perftop_init(void)
{
    int ret;
    int i;
    /* hash buckets init */
    for (i = 0; i < TSC_HASH_SIZE; i++) {
        INIT_HLIST_HEAD(&pid_hash[i]);
    }
    /* regestering the kretprobe for pick_next_task_fair */
    ret = register_kretprobe(&perftop_kretprobe);
    if (ret < 0) {
        pr_err("perftop: register_kretprobe failed, ret = %d\n", ret);
        return ret;
    }
    /* creating /proc/perftop */
    proc_file = proc_create("perftop", 0444, NULL, &perftop_proc_ops);
    if (!proc_file) {
        unregister_kretprobe(&perftop_kretprobe);
        pr_err("perftop: failed to create /proc/perftop\n");
        return -ENOMEM;
    }
    pr_info("perftop: module loaded\n");
    return 0;
}

static void __exit perftop_exit(void)
{
    int i;
    if (proc_file) {
        remove_proc_entry("perftop", NULL);
    }
    /* unregistering kretprobe and wait for any handler to complete */
    unregister_kretprobe(&perftop_kretprobe);
    pr_info("perftop: kretprobe unregistered, missed instances: %d\n",
            perftop_kretprobe.nmissed);
    spin_lock(&perftop_lock);
    for (i = 0; i < TSC_HASH_SIZE; i++) {
        struct hlist_node *tmp;
        struct perftop_entry *entry;
        hlist_for_each_entry_safe(entry, tmp, &pid_hash[i], hash_node) {
            hlist_del(&entry->hash_node);
            rb_erase(&entry->rb_node, &tasks_tree);
            kfree(entry);
        }
    }
    spin_unlock(&perftop_lock);
    pr_info("perftop: module unloaded\n");
}

module_init(perftop_init);
module_exit(perftop_exit);
