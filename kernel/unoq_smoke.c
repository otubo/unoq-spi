// SPDX-License-Identifier: GPL-2.0

#include <linux/module.h>
#include <linux/init.h>

static int __init unoq_smoke_init(void)
{
    pr_info("unoq: kernel module initialized\n");
    return 0;
}

static void __exit unoq_smoke_exit(void)
{
    pr_info("unoq: kernel module removed\n");
}

module_init(unoq_smoke_init);
module_exit(unoq_smoke_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Eduardo Otubo");
MODULE_DESCRIPTION("UNO Q kernel development smoke test");
MODULE_VERSION("0.1.0");
