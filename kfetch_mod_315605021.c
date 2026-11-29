#include <linux/init.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/utsname.h>
#include <linux/cpu.h>
#include <linux/mm.h>
#include <linux/timekeeping.h>
#include <linux/sched/signal.h>
#include <linux/rcupdate.h>

#include "kfetch.h"

/* Shared setting: retained across separate open()/close() calls. */
static int info_mask = KFETCH_FULL_INFO;
static DEFINE_MUTEX(mask_lock);

/* Each open file has its own output snapshot. */
struct kfetch_context {
    struct mutex lock;
    char buffer[KFETCH_BUF_SIZE];
    size_t length;
    bool ready;
};

static int kfetch_open(struct inode *inode, struct file *filp)
{
    struct kfetch_context *ctx;

    ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
    if (!ctx)
        return -ENOMEM;

    mutex_init(&ctx->lock);
    filp->private_data = ctx;
    return 0;
}

static int kfetch_release(struct inode *inode, struct file *filp)
{
    struct kfetch_context *ctx = filp->private_data;

    kfree(ctx);
    return 0;
}

static void kfetch_format_output(struct kfetch_context *ctx)
{
    static const char * const logo[] = {
        "       .-.",
        "      (.. |",
        "      <>  |",
        "     / --- \\",
        "    ( |   | )",
        "  |\\\\_)___(_//|",
        " <__)------(__>",
    };
    char info[KFETCH_BUF_SIZE];
    char *cursor;
    char *line;
    const char *left;
    size_t used = 0;
    size_t row = 0;

    memcpy(info, ctx->buffer, ctx->length);
    info[ctx->length] = '\0';
    cursor = info;

    while (row < ARRAY_SIZE(logo) || (cursor && *cursor)) {
        left = row < ARRAY_SIZE(logo) ? logo[row] : "";
        line = NULL;

        if (cursor && *cursor)
            line = strsep(&cursor, "\n");

        if (line && *line) {
            used += scnprintf(ctx->buffer + used,
                              sizeof(ctx->buffer) - used,
                              "%-20s%s\n", left, line);
        } else {
            used += scnprintf(ctx->buffer + used,
                              sizeof(ctx->buffer) - used,
                              "%s\n", left);
        }

        row++;
    }

    ctx->length = used;
}

static void kfetch_build_output(struct kfetch_context *ctx, int mask)
{
    const struct new_utsname *uts = utsname();
    char hostname[__NEW_UTS_LEN + 1];
    char separator[__NEW_UTS_LEN + 1];
    size_t hostname_len;
    size_t used = 0;

    strscpy(hostname, uts->nodename, sizeof(hostname));
    hostname_len = strlen(hostname);

    memset(separator, '-', hostname_len);
    separator[hostname_len] = '\0';

    used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                      "%s\n%s\n", hostname, separator);

    if (mask & KFETCH_RELEASE) {
        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "Kernel: %s\n", uts->release);
    }

    if (mask & KFETCH_NUM_CPUS) {
        unsigned int online;
        unsigned int total;

        cpus_read_lock();
        online = num_online_cpus();
        total = num_present_cpus();
        cpus_read_unlock();

        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "CPUs: %u / %u\n", online, total);
    }

    if (mask & KFETCH_CPU_MODEL) {
        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "CPU: %s\n", uts->machine);
    }

    if (mask & KFETCH_MEM) {
        struct sysinfo info;
        unsigned long long free_mb;
        unsigned long long total_mb;

        si_meminfo(&info);

        free_mb = ((unsigned long long)info.freeram * info.mem_unit)
                  >> 20;
        total_mb = ((unsigned long long)info.totalram * info.mem_unit)
                   >> 20;

        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "Mem: %llu MB / %llu MB\n",
                          free_mb, total_mb);
    }

    if (mask & KFETCH_UPTIME) {
        unsigned long long minutes;

        minutes = ktime_get_boottime_seconds() / 60;

        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "Uptime: %llu mins\n", minutes);
    }

    if (mask & KFETCH_NUM_PROCS) {
        struct task_struct *task;
        unsigned int count = 0;

        rcu_read_lock();
        for_each_process(task)
            count++;
        rcu_read_unlock();

        used += scnprintf(ctx->buffer + used, sizeof(ctx->buffer) - used,
                          "Procs: %u\n", count);
    }

    ctx->length = used;
}

static ssize_t kfetch_read(struct file *filp,
                          char __user *buffer,
                          size_t length,
                          loff_t *offset)
{
    struct kfetch_context *ctx = filp->private_data;
    ssize_t ret;
    int mask;

    if (!length)
        return 0;

    if (mutex_lock_interruptible(&ctx->lock))
        return -ERESTARTSYS;

    if (!ctx->ready) {
        mutex_lock(&mask_lock);
        mask = info_mask;
        mutex_unlock(&mask_lock);

        kfetch_build_output(ctx, mask);
        kfetch_format_output(ctx);
        ctx->ready = true;
    }

    ret = simple_read_from_buffer(buffer, length, offset,
                                  ctx->buffer, ctx->length);

    mutex_unlock(&ctx->lock);
    return ret;
}

static ssize_t kfetch_write(struct file *filp,
                           const char __user *buffer,
                           size_t length,
                           loff_t *offset)
{
    struct kfetch_context *ctx = filp->private_data;
    int new_mask;

    if (length != sizeof(new_mask))
        return -EINVAL;

    if (copy_from_user(&new_mask, buffer, sizeof(new_mask)))
        return -EFAULT;

    if (new_mask < 0 || (new_mask & ~KFETCH_FULL_INFO))
        return -EINVAL;

    if (mutex_lock_interruptible(&ctx->lock))
        return -ERESTARTSYS;

    mutex_lock(&mask_lock);
    info_mask = new_mask;
    mutex_unlock(&mask_lock);

    /* The next read on this file should build a fresh snapshot. */
    ctx->ready = false;
    ctx->length = 0;
    *offset = 0;

    mutex_unlock(&ctx->lock);
    return sizeof(new_mask);
}

static const struct file_operations kfetch_ops = {
    .owner   = THIS_MODULE,
    .open    = kfetch_open,
    .release = kfetch_release,
    .read    = kfetch_read,
    .write   = kfetch_write,
    .llseek  = no_llseek,
};

static struct miscdevice kfetch_device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name  = KFETCH_DEV_NAME,
    .fops  = &kfetch_ops,
};

static int __init kfetch_init(void)
{
    int ret;

    ret = misc_register(&kfetch_device);
    if (ret) {
        pr_err("kfetch: failed to register device: %d\n", ret);
        return ret;
    }

    pr_info("kfetch: device registered\n");
    return 0;
}

static void __exit kfetch_exit(void)
{
    misc_deregister(&kfetch_device);
    pr_info("kfetch: device unregistered\n");
}

module_init(kfetch_init);
module_exit(kfetch_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("315605021");
MODULE_DESCRIPTION("System information fetching kernel module");
