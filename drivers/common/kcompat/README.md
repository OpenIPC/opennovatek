# kcompat: kernel API compatibility for shared module sources

The open modules are written against Linux 5.10 (NA51103). Chips on older
kernels (NA51068: 4.9.118, NA51089: 4.19.91) compile the same sources with

    ccflags-y += -include .../kcompat/kcompat.h -I.../kcompat/include

(see `drivers/na51068/chip.mk`). `kcompat.h` maps the 5.10 interfaces the
shared code uses onto the older kernel, each block under the version that
introduced the interface, so on 5.10 it compiles to nothing:

| Interface | Since | On older kernels |
|---|---|---|
| `struct proc_ops` | 5.6 | `struct file_operations`, member names mapped |
| `.proc_read_iter = seq_read_iter` | 5.10 | `.read = seq_read` |
| `mmap_read_lock()` … | 5.8 | `mmap_sem` |
| `fallthrough` | 5.4 | the attribute |
| `static_assert()` | 5.1 | `_Static_assert` |
| `devm_platform_ioremap_resource()` | 5.1 | `devm_ioremap_resource()` |
| `platform_get_irq_optional()` | 5.4 | `platform_get_irq()` |
| `i2c_new_dummy_device()` | 5.3 | `i2c_new_dummy()`, NULL → `ERR_PTR(-ENODEV)` |
| `devm_clk_get_optional()` | 4.20 | `devm_clk_get()`, -ENOENT → NULL |
| `bitmap_zalloc()`, `bitmap_free()` | 4.19 | `kcalloc()` / `kfree()` |
| `array_size()`, `struct_size()` | 4.18 | saturating helpers |
| `proc_create_single()` | 4.17 | `proc_create_data()` + a seq_file open |
| `sched_setattr_nocheck()` | 4.16, not exported to modules in 4.19 | `sched_setscheduler_nocheck()` (policy and priority only) |
| `timer_setup()`, `from_timer()` | 4.15 | `__setup_timer()` with the timer as data |
| `kernel_read/write(f, buf, n, &pos)` | 4.14 | `vfs_read()` under `KERNEL_DS`, `__kernel_write()` |
| `sched_show_task()` exported | 4.14 | `show_stack()` |
| `kvmalloc()` family | 4.12 | `kmalloc` with `__vmalloc` fallback |
| `vfs_getattr(path, st, mask, flags)` | 4.11 | the two-argument call |

`include/` holds stubs for headers older kernels do not have
(`linux/build_bug.h`, `linux/sched/{clock,debug,signal,task}.h`,
`uapi/linux/sched/types.h`, `linux/bits.h`, `linux/overflow.h`,
`linux/prandom.h`, `linux/umh.h`, `linux/wait_bit.h`); each includes the
older header that had the contents. They are searched after the kernel's
own include paths, so a kernel that has the real header uses it.

Chip-specific glue (an SoC's own kernel interfaces) does not belong here but
in the chip's `include/` (e.g. `drivers/na51068/include/linux/soc/nvt/`).
