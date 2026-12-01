/* shell.c - 命令行解释器 */
#include "shell.h"
#include "kernel.h"
#include "lib.h"
#include "keyboard.h"
#include "clock.h"
#include "ata.h"
#include "vfs.h"
#include "partition.h"
#include "fs.h"
#include "process.h"
#include "bootinfo.h"
#include "serial.h"
#include "net.h"
#include "smp.h"
#include "pmm.h"
#include "vm.h"
#include "heap.h"
#include "sched.h"
#include "debug.h"
#include "power.h"
#include "acpi.h"
#include "apic.h"
#include "hpet.h"
#include "pci.h"
#include "rtc.h"
#include "fb.h"
#include "gfx.h"
#include "mouse.h"
#include "serial.h"
#include "net.h"
#include "smp.h"

#define PROMPT      "SODA> "
#define PROMPT_LEN  6
#define LINE_MAX    74
#define MAX_ARGS    16
#define HIST_MAX    16

static char  line_buf[LINE_MAX + 1];
static int   line_len;
static int   cursor_pos;
static int   prompt_row;

static char  history[HIST_MAX][LINE_MAX + 1];
static int   hist_count;
static int   hist_index;
static char  stash[LINE_MAX + 1];     /* 浏览历史时暂存当前输入 */

/* ---------- 重绘当前命令行 ---------- */
static void render_line(void) {
    terminal_clear_row((size_t)prompt_row);
    terminal_write_at((size_t)prompt_row, 0, PROMPT);
    terminal_write_at((size_t)prompt_row, PROMPT_LEN, line_buf);
    terminal_set_cursor((size_t)prompt_row,
                        (size_t)(PROMPT_LEN + cursor_pos));
}

/* ---------- 历史操作 ---------- */
static void hist_save(const char* cmd) {
    if (cmd[0] == 0) return;
    if (hist_count > 0 && strcmp(history[hist_count - 1], cmd) == 0) return;

    if (hist_count == HIST_MAX) {
        for (int i = 1; i < HIST_MAX; i++)
            memcpy(history[i - 1], history[i], LINE_MAX + 1);
        hist_count = HIST_MAX - 1;
    }
    int len = (int)strlen(cmd);
    if (len > LINE_MAX) len = LINE_MAX;
    memcpy(history[hist_count], cmd, (size_t)len);
    history[hist_count][len] = 0;
    hist_count++;
}

static void hist_prev(void) {
    if (hist_count == 0) return;
    if (hist_index == -1) {
        memcpy(stash, line_buf, LINE_MAX + 1);
        hist_index = hist_count - 1;
    } else if (hist_index > 0) {
        hist_index--;
    } else {
        return;
    }
    memcpy(line_buf, history[hist_index], LINE_MAX + 1);
    line_len    = (int)strlen(line_buf);
    cursor_pos  = line_len;
    render_line();
}

static void hist_next(void) {
    if (hist_index == -1) return;
    if (hist_index < hist_count - 1) {
        hist_index++;
        memcpy(line_buf, history[hist_index], LINE_MAX + 1);
    } else {
        hist_index = -1;
        memcpy(line_buf, stash, LINE_MAX + 1);
    }
    line_len   = (int)strlen(line_buf);
    cursor_pos = line_len;
    render_line();
}

/* ---------- 插入/删除字符 ---------- */
static void insert_char(char c) {
    if (line_len >= LINE_MAX) return;
    for (int i = line_len; i > cursor_pos; i--)
        line_buf[i] = line_buf[i - 1];
    line_buf[cursor_pos] = c;
    line_len++;
    cursor_pos++;
    line_buf[line_len] = 0;
    render_line();
}

static void delete_before(void) {
    if (cursor_pos == 0) return;
    for (int i = cursor_pos; i < line_len; i++)
        line_buf[i - 1] = line_buf[i];
    line_len--;
    cursor_pos--;
    line_buf[line_len] = 0;
    render_line();
}

static void delete_after(void) {
    if (cursor_pos >= line_len) return;
    for (int i = cursor_pos; i < line_len - 1; i++)
        line_buf[i] = line_buf[i + 1];
    line_len--;
    line_buf[line_len] = 0;
    render_line();
}

/* ---------- 命令实现 ---------- */
static void cmd_help(void) {
    kprintf("Built-in commands:\n");
    kprintf("  help                - show this help\n");
    kprintf("  clear / cls         - clear screen\n");
    kprintf("  echo <text>         - print text\n");
    kprintf("  uptime              - show system uptime\n");
    kprintf("  history             - show command history\n");
    kprintf("  memmap              - show E820 memory map\n");
    kprintf("  meminfo             - show physical memory stats\n");
    kprintf("  vminfo              - show virtual memory and heap stats\n");
    kprintf("  ps / threads        - list kernel threads\n");
    kprintf("  schedinfo           - show scheduler statistics\n");
    kprintf("  sleep <ms>          - sleep current thread\n");
    kprintf("  yield               - yield the CPU\n");
    kprintf("  wake <tid>          - wake a sleeping thread\n");
    kprintf("  poweroff            - ACPI power off\n");
    kprintf("  ls [path]           - list directory (default: CWD)\n");
    kprintf("  cd <path>           - change directory (no arg = root)\n");
    kprintf("  pwd                 - print working directory\n");
    kprintf("  mkdir <path>        - create directory\n");
    kprintf("  cat <file>          - display file contents\n");
    kprintf("  write <file> <text> - create/overwrite file\n");
    kprintf("  stat <path>         - show file status\n");
    kprintf("  rename <old> <new>  - rename in the same directory\n");
    kprintf("  rm <file>           - delete file or empty directory\n");
    kprintf("  run <elf|sef>       - load and run an ELF or SEF from VFS\n");
    kprintf("  soda-desktop        - start the SODA graphical desktop\n");
    kprintf("  mount / mounts     - show filesystem information and mounts\n");
    kprintf("  lspci               - list PCI devices\n");
    kprintf("  acpi / apic / hpet  - platform controller info\n");
    kprintf("  date                - read CMOS RTC\n");
    kprintf("  mouse               - PS/2 mouse status\n");
    kprintf("  fbinfo              - framebuffer console info\n");
    kprintf("  reboot              - reset the machine\n");
    kprintf("  netinfo / netstat   - network status and ARP/sockets\n");
    kprintf("  ping <ip> [count]   - ICMP echo\n");
    kprintf("  dhcp                - run DHCP client\n");
    kprintf("  dns <name>          - resolve an A record\n");
    kprintf("  udp <ip> <port> <text> - send UDP and wait reply\n");
    kprintf("  udpserver <port> [sec] - UDP echo server\n");
    kprintf("  tcpclient <ip> <port> [text] - TCP client\n");
    kprintf("  tcpserver <port> [sec] - TCP echo server\n");
    kprintf("  smpinfo             - show per-CPU state\n");
    kprintf("  tcpbig <ip> <port> [bytes] - TCP multi-segment echo\n");
    kprintf("  disk                - ATA info\n");
    kprintf("  partlist            - list MBR/GPT partitions and filesystems\n");
    kprintf("  partinit <mbr|gpt> yes - write an empty partition table\n");
    kprintf("  partcreate <start_mb> <size_mb> <type> - create partition\n");
    kprintf("  partcreate <size_mb> <type> - create at first free space\n");
    kprintf("  partdelete <n>      - delete partition n\n");
    kprintf("  mount [n]           - show mounts or switch root partition (0=whole disk)\n");
    kprintf("  sync                - flush current filesystem\n");
    kprintf("  hexdump <lba>       - dump raw sector\n");
    kprintf("  halt                - halt the system\n");
    debug_print_help();
}

static void cmd_history(void) {
    for (int i = 0; i < hist_count; i++)
        kprintf("%2d  %s\n", i + 1, history[i]);
}

static void cmd_clear(void) {
    terminal_clear();
    prompt_row = 0;
    terminal_write_at(0, 0, PROMPT);
    terminal_set_cursor(0, PROMPT_LEN);
}

/* 分割参数，原地修改 line（把空格换成 0） */
static int split_args(char* line, char* argv[], int max) {
    int   argc = 0;
    char* p = line;
    while (*p == ' ') p++;
    if (!*p) return 0;
    while (*p && argc < max) {
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
        while (*p == ' ') p++;
    }
    return argc;
}

static int parse_u64(const char* s, uint64_t* out) {
    if (!s || !*s) return -1;

    uint64_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (uint64_t)(*s - '0');
        if (v > 3600000ULL) return -1;
    }
    *out = v;
    return 0;
}

static void fs_error(int r) {
    switch (r) {
        case VFS_ERR_NOENT:    kprintf("Path not found.\n"); break;
        case VFS_ERR_EXIST:    kprintf("Already exists.\n"); break;
        case VFS_ERR_NOTDIR:   kprintf("Not a directory.\n"); break;
        case VFS_ERR_ISDIR:    kprintf("Is a directory.\n"); break;
        case VFS_ERR_FULL:     kprintf("Disk full.\n"); break;
        case VFS_ERR_IO:       kprintf("I/O error.\n"); break;
        case VFS_ERR_INVAL:    kprintf("Invalid path or name.\n"); break;
        case VFS_ERR_NOTEMPTY: kprintf("Directory not empty.\n"); break;
        case VFS_ERR_NOTMOUNT: kprintf("No filesystem mounted.\n"); break;
        case VFS_ERR_NOMEM:    kprintf("Out of memory.\n"); break;
        default:               kprintf("Filesystem error (%d).\n", r); break;
    }
}

static void execute(char* line) {
    char* argv[MAX_ARGS];
    int argc = split_args(line, argv, MAX_ARGS);
    if (argc == 0) return;

    if (strcmp(argv[0], "help") == 0) {
        cmd_help();
        return;
    }
    if (strcmp(argv[0], "clear") == 0 || strcmp(argv[0], "cls") == 0) {
        cmd_clear();
        return;
    }
    if (strcmp(argv[0], "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            if (i > 1) kprintf(" ");
            kprintf("%s", argv[i]);
        }
        kprintf("\n");
        return;
    }
    if (strcmp(argv[0], "uptime") == 0) {
        clock_print_uptime();
        return;
    }
    if (strcmp(argv[0], "memmap") == 0) {
        bootinfo_print_map();
        return;
    }
    if (strcmp(argv[0], "meminfo") == 0 || strcmp(argv[0], "pmm") == 0) {
        pmm_print_stats();
        return;
    }
    if (strcmp(argv[0], "vminfo") == 0) {
        vm_print_info();
        heap_print_stats();
        return;
    }
    if (strcmp(argv[0], "ps") == 0 || strcmp(argv[0], "threads") == 0) {
        sched_print_threads();
        sched_print_info();
        return;
    }
    if (strcmp(argv[0], "schedinfo") == 0) {
        sched_print_info();
        return;
    }
    if (strcmp(argv[0], "sleep") == 0) {
        uint64_t ms = 0;
        if (argc < 2 || parse_u64(argv[1], &ms) != 0) {
            kprintf("usage: sleep <ms>\n");
            return;
        }
        uint32_t before = clock_ticks();
        thread_sleep_ms(ms);
        uint32_t after = clock_ticks();
        kprintf("Slept %llu ms (%u ticks).\n",
                (unsigned long long)ms, (unsigned int)(after - before));
        return;
    }
    if (strcmp(argv[0], "yield") == 0) {
        thread_yield();
        return;
    }
    if (strcmp(argv[0], "wake") == 0) {
        uint64_t tid = 0;
        if (argc < 2 || parse_u64(argv[1], &tid) != 0) {
            kprintf("usage: wake <tid>\n");
            return;
        }
        int r = thread_wakeup(tid);
        if (r == 0) kprintf("Thread %llu woken.\n", (unsigned long long)tid);
        else        kprintf("Thread %llu is not sleeping.\n", (unsigned long long)tid);
        return;
    }
    if (strcmp(argv[0], "history") == 0) {
        cmd_history();
        return;
    }
    if (strcmp(argv[0], "poweroff") == 0 ||
        strcmp(argv[0], "shutdown") == 0) {
        poweroff();
    }
    if (strcmp(argv[0], "halt") == 0) {
        kprintf("System halted. Use QEMU window close / Ctrl+Alt+Q.\n");
        for (;;) __asm__ __volatile__("cli; hlt");
    }
    /* ---- disk 命令 ---- */
    if (strcmp(argv[0], "disk") == 0) {
        if (!ata_is_present()) {
            kprintf("No ATA disk detected.\n");
            kprintf("Start QEMU with -drive format=raw,file=disk.img,if=ide,index=0\n");
            return;
        }
        kprintf("ATA Disk Information:\n");
        kprintf("  Model:   %s\n", ata_get_model());
        kprintf("  Sectors: %u (%.2u KB)\n",
                ata_get_sector_count(),
                ata_get_sector_count() * 512 / 1024);
        return;
    }

    /* ---- hexdump <lba> ---- */
    if (strcmp(argv[0], "hexdump") == 0 && argc >= 2) {
        if (!ata_is_present()) {
            kprintf("No ATA disk.\n");
            return;
        }
        uint32_t lba = 0;
        for (const char* p = argv[1]; *p; p++) {
            if (*p < '0' || *p > '9') { kprintf("Invalid LBA: %s\n", argv[1]); return; }
            lba = lba * 10 + (uint32_t)(*p - '0');
        }
        static uint8_t sec[ATA_SECTOR_SIZE];
        int r = ata_read_sector(lba, sec);
        if (r != ATA_OK) {
            kprintf("Read failed (code %d).\n", r);
            return;
        }
        kprintf("Sector %u (0x%x):\n", lba, lba);
        for (int row = 0; row < 32; row++) {
            kprintf("%04x: ", row * 16);
            for (int col = 0; col < 16; col++) {
                kprintf("%02x ", sec[row * 16 + col]);
            }
            kprintf(" |");
            for (int col = 0; col < 16; col++) {
                uint8_t c = sec[row * 16 + col];
                kprintf("%c", (c >= 0x20 && c < 0x7F) ? c : '.');
            }
            kprintf("|\n");
        }
        return;
    }

    /* ---- diskwrite <lba> <text> ---- */
    if (strcmp(argv[0], "diskwrite") == 0 && argc >= 3) {
        if (!ata_is_present()) {
            kprintf("No ATA disk.\n");
            return;
        }
        uint32_t lba = 0;
        for (const char* p = argv[1]; *p; p++) {
            if (*p < '0' || *p > '9') { kprintf("Invalid LBA: %s\n", argv[1]); return; }
            lba = lba * 10 + (uint32_t)(*p - '0');
        }
        static uint8_t sec[ATA_SECTOR_SIZE];
        memset(sec, 0, ATA_SECTOR_SIZE);
        /* 拼接 argv[2..] */
        int pos = 0;
        for (int i = 2; i < argc && pos < 500; i++) {
            if (i > 2 && pos < 500) sec[pos++] = ' ';
            for (const char* p = argv[i]; *p && pos < 500; p++)
                sec[pos++] = (uint8_t)*p;
        }
        int r = ata_write_sector(lba, sec);
        if (r != ATA_OK) {
            kprintf("Write failed (code %d).\n", r);
            return;
        }
        kprintf("Wrote %d bytes to sector %u.\n", pos, lba);
        return;
    }
    if (strcmp(argv[0], "partlist") == 0 || strcmp(argv[0], "partitions") == 0) {
        block_device_t* disk = blockdev_disk();
        if (!disk || !disk->present) {
            kprintf("No ATA disk.\n");
            return;
        }
        part_table_t* table = 0;
        if (partition_scan(disk, &table) != 0 || !table) {
            kprintf("Partition table read failed.\n");
            return;
        }
        partition_print(table);
        if (table->type == PART_TABLE_NONE) {
            fs_type_t ft = fs_probe(disk);
            kprintf("  raw: %s\n", fs_type_name(ft));
        } else {
            partition_add_bdevs(table);
            for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
                part_entry_t* p = &table->entries[i];
                if (!p->used) continue;
                block_device_t* bdev = blockdev_find_partition(p->number);
                if (!bdev) continue;
                fs_type_t ft = fs_probe(bdev);
                kprintf("  p%d %-10s %8u MB  %s%s\n",
                        p->number, bdev->name,
                        (unsigned int)((uint64_t)p->sectors * 512 / (1024 * 1024)),
                        fs_type_name(ft),
                        (vfs_mounted() && vfs_current_partition() == p->number) ? "  *mounted" : "");
            }
        }
        partition_free(table);
        return;
    }

    if (strcmp(argv[0], "partinit") == 0) {
        if (argc < 3 || strcmp(argv[2], "yes") != 0) {
            kprintf("usage: partinit <mbr|gpt> yes\n");
            kprintf("warning: this erases the partition table.\n");
            return;
        }
        part_table_type_t type;
        if (strcmp(argv[1], "mbr") == 0) type = PART_TABLE_MBR;
        else if (strcmp(argv[1], "gpt") == 0) type = PART_TABLE_GPT;
        else {
            kprintf("usage: partinit <mbr|gpt> yes\n");
            return;
        }
        block_device_t* disk = blockdev_disk();
        if (!disk || !disk->present) { kprintf("No ATA disk.\n"); return; }
        vfs_sync();
        int r = partition_mklabel(disk, type);
        if (r != VFS_OK) fs_error(r);
        else kprintf("Wrote empty %s partition table.\n", partition_table_name(type));
        return;
    }

    if (strcmp(argv[0], "partcreate") == 0) {
        uint64_t start_mb = 0, size_mb = 0;
        const char* type = 0;
        int auto_start = 0;
        if (argc == 3) {
            if (parse_u64(argv[1], &size_mb) != 0) {
                kprintf("usage: partcreate <size_mb> <type>\n");
                return;
            }
            type = argv[2];
            auto_start = 1;
        } else if (argc >= 4) {
            if (strcmp(argv[1], "auto") == 0) {
                auto_start = 1;
                if (parse_u64(argv[2], &size_mb) != 0) {
                    kprintf("usage: partcreate auto <size_mb> <type>\n");
                    return;
                }
                type = argv[3];
            } else {
                if (parse_u64(argv[1], &start_mb) != 0 ||
                    parse_u64(argv[2], &size_mb) != 0) {
                    kprintf("usage: partcreate <start_mb> <size_mb> <type>\n");
                    return;
                }
                type = argv[3];
            }
        } else {
            kprintf("usage: partcreate <start_mb> <size_mb> <type>\n");
            kprintf("       partcreate <size_mb> <type>\n");
            return;
        }
        block_device_t* disk = blockdev_disk();
        if (!disk || !disk->present) { kprintf("No ATA disk.\n"); return; }
        vfs_sync();
        int r = partition_create_mb(disk, (uint32_t)start_mb, (uint32_t)size_mb,
                                    type, auto_start);
        if (r == VFS_OK) kprintf("Partition created.\n");
        else fs_error(r);
        return;
    }

    if (strcmp(argv[0], "partdelete") == 0 && argc >= 2) {
        uint64_t n = 0;
        if (parse_u64(argv[1], &n) != 0 || n < 1) {
            kprintf("usage: partdelete <n>\n");
            return;
        }
        block_device_t* disk = blockdev_disk();
        if (!disk || !disk->present) { kprintf("No ATA disk.\n"); return; }
        vfs_sync();
        int r = partition_delete(disk, (int)n);
        if (r == VFS_OK) kprintf("Partition %llu deleted.\n", (unsigned long long)n);
        else fs_error(r);
        return;
    }

    if (strcmp(argv[0], "ls") == 0 || strcmp(argv[0], "dir") == 0) {
        const char* path = (argc >= 2) ? argv[1] : NULL;
        int r = vfs_ls(path);
        if (r != VFS_OK) fs_error(r);
        return;
    }

    if (strcmp(argv[0], "cd") == 0) {
        const char* path = (argc >= 2) ? argv[1] : "/";
        int r = vfs_chdir(path);
        if (r != VFS_OK) fs_error(r);
        return;
    }

    if (strcmp(argv[0], "pwd") == 0) {
        char buf[256];
        vfs_getcwd(buf, sizeof(buf));
        kprintf("%s\n", buf);
        return;
    }

    if (strcmp(argv[0], "mkdir") == 0 || strcmp(argv[0], "md") == 0) {
        if (argc < 2) { kprintf("usage: mkdir <path>\n"); return; }
        int r = vfs_mkdir_path(argv[1]);
        if (r == VFS_OK) kprintf("Directory created.\n");
        else             fs_error(r);
        return;
    }

    if (strcmp(argv[0], "cat") == 0) {
        if (argc < 2) { kprintf("usage: cat <file>\n"); return; }
        int r = vfs_cat(argv[1]);
        if (r == VFS_OK) kprintf("\n");
        else             fs_error(r);
        return;
    }

    if (strcmp(argv[0], "write") == 0) {
        if (argc < 2) { kprintf("usage: write <file> [text...]\n"); return; }
        static uint8_t buf[1024];
        int len = 0;
        for (int i = 2; i < argc; i++) {
            if (i > 2 && len < (int)sizeof(buf) - 1) buf[len++] = ' ';
            for (const char* q = argv[i]; *q && len < (int)sizeof(buf) - 1; q++)
                buf[len++] = (uint8_t)*q;
        }
        int r = vfs_write_path(argv[1], buf, (uint32_t)len);
        if (r == VFS_OK) kprintf("Wrote %d bytes to %s.\n", len, argv[1]);
        else             fs_error(r);
        return;
    }

    if (strcmp(argv[0], "stat") == 0) {
        if (argc < 2) { kprintf("usage: stat <path>\n"); return; }
        vfs_stat_t st;
        int r = vfs_stat_path(argv[1], &st);
        if (r != VFS_OK) {
            fs_error(r);
            return;
        }
        kprintf("Name:    %s\n", st.name);
        kprintf("Type:    %s\n", st.type == VFS_TYPE_DIR ? "directory" : "file");
        kprintf("Size:    %u\n", (unsigned int)st.size);
        kprintf("Cluster: %u\n", (unsigned int)st.cluster);
        return;
    }

    if (strcmp(argv[0], "rename") == 0 || strcmp(argv[0], "mv") == 0) {
        if (argc < 3) { kprintf("usage: rename <old> <new>\n"); return; }
        int r = vfs_rename_path(argv[1], argv[2]);
        if (r == VFS_OK) kprintf("Renamed.\n");
        else             fs_error(r);
        return;
    }

    if (strcmp(argv[0], "rm") == 0 || strcmp(argv[0], "del") == 0) {
        if (argc < 2) { kprintf("usage: rm <file>\n"); return; }
        int r = vfs_unlink_path(argv[1]);
        if (r == VFS_OK) kprintf("Deleted %s.\n", argv[1]);
        else             fs_error(r);
        return;
    }

    if (strcmp(argv[0], "mounts") == 0) {
        vfs_print_info();
        return;
    }

    if (strcmp(argv[0], "mount") == 0) {
        if (argc < 2) {
            vfs_print_info();
            return;
        }
        uint64_t n = 0;
        if (parse_u64(argv[1], &n) != 0) {
            kprintf("usage: mount [partition]\n");
            return;
        }
        int r = vfs_mount_partition((int)n);
        if (r == VFS_OK) {
            kprintf("Mounted partition %llu.\n", (unsigned long long)n);
            vfs_print_info();
        } else {
            fs_error(r);
        }
        return;
    }

    if (strcmp(argv[0], "df") == 0 || strcmp(argv[0], "bpb") == 0 ||
        strcmp(argv[0], "fsinfo") == 0) {
        vfs_print_info();
        return;
    }

    if (strcmp(argv[0], "sync") == 0) {
        int r = vfs_sync();
        if (r == VFS_OK) kprintf("Filesystem synced.\n");
        else fs_error(r);
        return;
    }

    if (strcmp(argv[0], "run") == 0) {
        if (argc < 2) { kprintf("usage: run <elf|sef>\n"); return; }
        int pid = process_create_from_file(argv[1], "user");
        if (pid < 0) {
            kprintf("run: failed to load %s\n", argv[1]);
            return;
        }
        process_t* proc = process_find(pid);
        if (!proc) {
            kprintf("run: process disappeared\n");
            return;
        }
        int code = 0;
        int jr = thread_join(proc->thread_id, &code);
        process_free(proc);
        if (jr == 0) kprintf("Process %d exited with code %d.\n", pid, code);
        else         kprintf("run: wait failed.\n");
        return;
    }

    if (strcmp(argv[0], "soda-desktop") == 0 || strcmp(argv[0], "desktop") == 0) {
        if (!fb_active()) {
            kprintf("Desktop requires a VBE linear framebuffer.\n");
            return;
        }
        mouse_set_desktop_mode(1);
        gfx_splash();
        int pid = process_create_from_image("soda-wm", "soda-wm");
        if (pid < 0) {
            mouse_set_desktop_mode(0);
            fb_clear();
            kprintf("Desktop: failed to start window manager.\n");
            return;
        }
        process_t* proc = process_find(pid);
        if (!proc) {
            mouse_set_desktop_mode(0);
            fb_clear();
            kprintf("Desktop: window manager disappeared.\n");
            return;
        }
        int code = 0;
        int jr = thread_join(proc->thread_id, &code);
        process_free(proc);
        mouse_set_desktop_mode(0);
        fb_clear();
        if (jr == 0) kprintf("Desktop closed (exit %d).\n", code);
        else         kprintf("Desktop wait failed.\n");
        return;
    }

    if (strcmp(argv[0], "lspci") == 0 || strcmp(argv[0], "pci") == 0) {
        pci_print_devices();
        return;
    }
    if (strcmp(argv[0], "acpi") == 0) {
        acpi_print_info();
        return;
    }
    if (strcmp(argv[0], "apic") == 0 || strcmp(argv[0], "ioapic") == 0) {
        apic_print_info();
        return;
    }
    if (strcmp(argv[0], "hpet") == 0) {
        hpet_print_info();
        return;
    }
    if (strcmp(argv[0], "date") == 0 || strcmp(argv[0], "time") == 0) {
        rtc_print_info();
        return;
    }
    if (strcmp(argv[0], "mouse") == 0) {
        mouse_print_status();
        return;
    }
    if (strcmp(argv[0], "fbinfo") == 0 || strcmp(argv[0], "fb") == 0) {
        fb_print_info();
        return;
    }
    if (strcmp(argv[0], "serial") == 0) {
        serial_print_info();
        return;
    }
    if (strcmp(argv[0], "reboot") == 0 || strcmp(argv[0], "reset") == 0) {
        acpi_reboot();
    }

    if (strcmp(argv[0], "smpinfo") == 0 || strcmp(argv[0], "cpus") == 0) {
        smp_print_info();
        sched_print_threads();
        sched_print_info();
        return;
    }

    if (strcmp(argv[0], "netinfo") == 0 || strcmp(argv[0], "ifconfig") == 0) {
        net_print_info();
        net_print_arp();
        return;
    }

    if (strcmp(argv[0], "netstat") == 0) {
        net_print_info();
        net_print_sockets();
        net_print_arp();
        return;
    }

    if (strcmp(argv[0], "dhcp") == 0) {
        if (net_dhcp() == 0) {
            kprintf("DHCP: bound\n");
            net_print_info();
        } else {
            kprintf("DHCP: failed\n");
        }
        return;
    }

    if (strcmp(argv[0], "ping") == 0) {
        uint32_t ip = 0;
        uint64_t count = 4;
        if (argc < 2 || net_parse_ip(argv[1], &ip) != 0) {
            kprintf("usage: ping <ip> [count]\n");
            return;
        }
        if (argc >= 3 && parse_u64(argv[2], &count) != 0) {
            kprintf("usage: ping <ip> [count]\n");
            return;
        }
        if (count > 32) count = 32;
        net_ping(ip, (uint32_t)count, 1000);
        return;
    }

    if (strcmp(argv[0], "dns") == 0) {
        uint32_t ip = 0;
        if (argc < 2) {
            kprintf("usage: dns <name>\n");
            return;
        }
        if (net_dns_resolve(argv[1], &ip, 2000) == 0) {
            char buf[16];
            kprintf("DNS: %s = %s\n", argv[1], net_ip_string(ip, buf));
        } else {
            kprintf("DNS: resolve failed\n");
        }
        return;
    }

    if (strcmp(argv[0], "udp") == 0) {
        uint32_t ip = 0;
        uint16_t port = 0;
        if (argc < 3 || net_parse_ip(argv[1], &ip) != 0 ||
            net_parse_port(argv[2], &port) != 0) {
            kprintf("usage: udp <ip> <port> <text>\n");
            return;
        }
        static uint8_t out[1024];
        int len = 0;
        for (int i = 3; i < argc; i++) {
            if (i > 3 && len < (int)sizeof(out) - 1) out[len++] = ' ';
            for (const char* q = argv[i]; *q && len < (int)sizeof(out) - 1; q++)
                out[len++] = (uint8_t)*q;
        }
        int fd = net_socket(NET_SOCK_UDP);
        if (fd < 0) {
            kprintf("UDP: socket failed\n");
            return;
        }
        if (net_sendto(fd, ip, port, out, (uint32_t)len) != 0) {
            kprintf("UDP: send failed\n");
            net_close(fd);
            return;
        }
        uint8_t in[1024];
        uint32_t src_ip = 0;
        uint16_t src_port = 0;
        int n = net_recvfrom(fd, in, sizeof(in) - 1, &src_ip, &src_port, 2000);
        if (n >= 0) {
            char buf[16];
            in[n] = 0;
            kprintf("UDP: reply from %s:%u len=%d: %s\n",
                    net_ip_string(src_ip, buf), (unsigned int)src_port, n, in);
        } else {
            kprintf("UDP: timeout\n");
        }
        net_close(fd);
        return;
    }

    if (strcmp(argv[0], "udpserver") == 0) {
        uint16_t port = 0;
        uint64_t seconds = 30;
        if (argc < 2 || net_parse_port(argv[1], &port) != 0 ||
            (argc >= 3 && parse_u64(argv[2], &seconds) != 0)) {
            kprintf("usage: udpserver <port> [seconds]\n");
            return;
        }
        int fd = net_socket(NET_SOCK_UDP);
        if (fd < 0 || net_bind(fd, port) != 0) {
            kprintf("UDP server: bind failed\n");
            if (fd >= 0) net_close(fd);
            return;
        }
        kprintf("UDP server on port %u for %llu seconds\n",
                (unsigned int)port, (unsigned long long)seconds);
        uint32_t start = clock_ticks();
        uint32_t duration = (uint32_t)(seconds * clock_hz());
        uint32_t count = 0;
        while ((uint32_t)(clock_ticks() - start) < duration) {
            uint8_t buf[1024];
            uint32_t src_ip = 0;
            uint16_t src_port = 0;
            int n = net_recvfrom(fd, buf, sizeof(buf), &src_ip, &src_port, 200);
            if (n > 0) {
                char ipbuf[16];
                net_sendto(fd, src_ip, src_port, buf, (uint32_t)n);
                kprintf("UDP server: echoed %d bytes to %s:%u\n",
                        n, net_ip_string(src_ip, ipbuf), (unsigned int)src_port);
                count++;
            }
        }
        kprintf("UDP server: %u packet(s)\n", (unsigned int)count);
        net_close(fd);
        return;
    }

    if (strcmp(argv[0], "tcpclient") == 0) {
        uint32_t ip = 0;
        uint16_t port = 0;
        if (argc < 3 || net_parse_ip(argv[1], &ip) != 0 ||
            net_parse_port(argv[2], &port) != 0) {
            kprintf("usage: tcpclient <ip> <port> [text]\n");
            return;
        }
        static uint8_t out[1024];
        int len = 0;
        for (int i = 3; i < argc; i++) {
            if (i > 3 && len < (int)sizeof(out) - 1) out[len++] = ' ';
            for (const char* q = argv[i]; *q && len < (int)sizeof(out) - 1; q++)
                out[len++] = (uint8_t)*q;
        }
        if (len == 0) {
            const char* hello = "hello from soda";
            while (hello[len]) { out[len] = (uint8_t)hello[len]; len++; }
        }
        int fd = net_socket(NET_SOCK_TCP);
        if (fd < 0) {
            kprintf("TCP client: socket failed\n");
            return;
        }
        if (net_connect(fd, ip, port, 3000) != 0) {
            kprintf("TCP client: connect failed\n");
            net_close(fd);
            return;
        }
        kprintf("TCP client: connected\n");
        int sent = net_send(fd, out, (uint32_t)len);
        kprintf("TCP client: sent %d bytes\n", sent);
        uint8_t in[1024];
        int n = net_recv(fd, in, sizeof(in) - 1, 2000);
        if (n > 0) {
            in[n] = 0;
            kprintf("TCP client: received %d bytes: %s\n", n, in);
        } else {
            kprintf("TCP client: no reply (%d)\n", n);
        }
        net_close(fd);
        return;
    }

    if (strcmp(argv[0], "tcpserver") == 0) {
        uint16_t port = 0;
        uint64_t seconds = 30;
        if (argc < 2 || net_parse_port(argv[1], &port) != 0 ||
            (argc >= 3 && parse_u64(argv[2], &seconds) != 0)) {
            kprintf("usage: tcpserver <port> [seconds]\n");
            return;
        }
        int fd = net_socket(NET_SOCK_TCP);
        if (fd < 0 || net_bind(fd, port) != 0 || net_listen(fd) != 0) {
            kprintf("TCP server: listen failed\n");
            if (fd >= 0) net_close(fd);
            return;
        }
        kprintf("TCP server on port %u, waiting for connection\n",
                (unsigned int)port);
        uint32_t peer_ip = 0;
        uint16_t peer_port = 0;
        if (net_accept(fd, &peer_ip, &peer_port, 15000) != 0) {
            kprintf("TCP server: accept timeout\n");
            net_close(fd);
            return;
        }
        char ipbuf[16];
        kprintf("TCP server: connection from %s:%u\n",
                net_ip_string(peer_ip, ipbuf), (unsigned int)peer_port);

        uint32_t start = clock_ticks();
        uint32_t duration = (uint32_t)(seconds * clock_hz());
        uint32_t total = 0;
        while ((uint32_t)(clock_ticks() - start) < duration) {
            uint8_t buf[1024];
            int n = net_recv(fd, buf, sizeof(buf), 1000);
            if (n > 0) {
                total += (uint32_t)n;
                net_send(fd, buf, (uint32_t)n);
                kprintf("TCP server: echoed %d bytes (total %u)\n",
                        n, (unsigned int)total);
            } else if (n == 0) {
                kprintf("TCP server: peer closed, total %u bytes\n",
                        (unsigned int)total);
                break;
            }
        }
        net_close(fd);
        return;
    }

    if (strcmp(argv[0], "tcpbig") == 0) {
        uint32_t ip = 0;
        uint16_t port = 0;
        uint64_t bytes = 3000;
        if (argc < 3 || net_parse_ip(argv[1], &ip) != 0 ||
            net_parse_port(argv[2], &port) != 0 ||
            (argc >= 4 && parse_u64(argv[3], &bytes) != 0)) {
            kprintf("usage: tcpbig <ip> <port> [bytes]\n");
            return;
        }
        if (bytes < 1) bytes = 1;
        if (bytes > 8192) bytes = 8192;

        int fd = net_socket(NET_SOCK_TCP);
        if (fd < 0) {
            kprintf("TCP big: socket failed\n");
            return;
        }
        if (net_connect(fd, ip, port, 3000) != 0) {
            kprintf("TCP big: connect failed\n");
            net_close(fd);
            return;
        }

        uint8_t* out = kmalloc(8192);
        uint8_t* in = kmalloc(8192);
        if (!out || !in) {
            if (out) kfree(out);
            if (in) kfree(in);
            kprintf("TCP big: no memory\n");
            net_close(fd);
            return;
        }
        for (uint32_t i = 0; i < (uint32_t)bytes; i++) {
            out[i] = (uint8_t)((i * 37u + 11u) & 0xFF);
        }

        int sent = net_send(fd, out, (uint32_t)bytes);
        kprintf("TCP big: sent %d/%llu bytes\n", sent, (unsigned long long)bytes);

        uint32_t received = 0;
        uint32_t waited = 0;
        while (received < (uint32_t)bytes && waited < 5000) {
            int n = net_recv(fd, in + received,
                             (uint32_t)bytes - received, 1000);
            if (n > 0) {
                received += (uint32_t)n;
                waited = 0;
            } else if (n == 0) {
                break;
            } else {
                waited += 1000;
            }
        }

        int match = (received == (uint32_t)bytes) &&
                    (memcmp(in, out, (uint32_t)bytes) == 0);
        kprintf("TCP big: received %u bytes, %s\n",
                (unsigned int)received, match ? "PASS" : "FAIL");
        kfree(out);
        kfree(in);
        net_close(fd);
        return;
    }

    if (debug_dispatch(argc, argv)) return;

    kprintf("Unknown command: %s\n", argv[0]);
    kprintf("Type 'help' for a list of commands.\n");
}

/* ---------- 主循环 ---------- */
void shell_run(void) {
    line_len    = 0;
    cursor_pos  = 0;
    line_buf[0] = 0;
    hist_count  = 0;
    hist_index  = -1;
    prompt_row  = (int)terminal_get_row();

    terminal_write_at((size_t)prompt_row, 0, PROMPT);
    terminal_set_cursor((size_t)prompt_row, PROMPT_LEN);
    serial_write(PROMPT);

    for (;;) {
        int c = keyboard_getchar();
        if (c < 0) c = serial_getchar();
        if (c < 0) {
            __asm__ __volatile__("hlt");
            continue;
        }

        /* 普通可打印字符 */
        if (c >= 0x20 && c <= 0x7E) {
            insert_char((char)c);
            continue;
        }

        switch (c) {
            case '\n':
                /* 提交命令 */
                line_buf[line_len] = 0;
                terminal_set_cursor((size_t)prompt_row,
                                    (size_t)(PROMPT_LEN + line_len));
                serial_write(line_buf);
                kprintf("\n");
                hist_save(line_buf);
                execute(line_buf);
                line_len   = 0;
                cursor_pos = 0;
                line_buf[0] = 0;
                hist_index = -1;
                prompt_row = (int)terminal_get_row();
                terminal_write_at((size_t)prompt_row, 0, PROMPT);
                terminal_set_cursor((size_t)prompt_row, PROMPT_LEN);
                serial_write(PROMPT);
                break;

            case '\b':
                delete_before();
                break;

            case KEY_UP:
                hist_prev();
                break;

            case KEY_DOWN:
                hist_next();
                break;

            case KEY_LEFT:
                if (cursor_pos > 0) {
                    cursor_pos--;
                    terminal_set_cursor((size_t)prompt_row,
                                        (size_t)(PROMPT_LEN + cursor_pos));
                }
                break;

            case KEY_RIGHT:
                if (cursor_pos < line_len) {
                    cursor_pos++;
                    terminal_set_cursor((size_t)prompt_row,
                                        (size_t)(PROMPT_LEN + cursor_pos));
                }
                break;

            case KEY_HOME:
                cursor_pos = 0;
                terminal_set_cursor((size_t)prompt_row, PROMPT_LEN);
                break;

            case KEY_END:
                cursor_pos = line_len;
                terminal_set_cursor((size_t)prompt_row,
                                    (size_t)(PROMPT_LEN + line_len));
                break;

            case KEY_DELETE:
                delete_after();
                break;
        }
    }
}
