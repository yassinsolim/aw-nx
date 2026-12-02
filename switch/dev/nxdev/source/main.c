// nxdev: Switch-side dev helper. Prints system info, then serves a small TCP
// command protocol on port 5555 for file transfer, listing, reboot and chainload,
// the auto-sleep plans, the SD card's sysmodules and the console's power log.
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define PORT 5555
#define BUFSZ (1024 * 1024)

static char g_io[BUFSZ];
static bool g_quit;
static char g_next[FS_MAX_PATH];
static char g_next_args[1024];

static const SocketInitConfig s_sockcfg = {
    .tcp_tx_buf_size = 0x40000,
    .tcp_rx_buf_size = 0x80000,
    .tcp_tx_buf_max_size = 0x200000,
    .tcp_rx_buf_max_size = 0x400000,
    .udp_tx_buf_size = 0x2400,
    .udp_rx_buf_size = 0xA500,
    .sb_efficiency = 8,
    .num_bsd_sessions = 3,
    .bsd_service_type = BsdServiceType_User,
};

static int sendall(int fd, const void *p, size_t n) {
    const char *c = (const char *)p;
    while (n) {
        ssize_t w = send(fd, c, n, 0);
        if (w <= 0) return -1;
        c += w; n -= (size_t)w;
    }
    return 0;
}

static int sendf(int fd, const char *fmt, ...) {
    char b[2048];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    if (fd == STDOUT_FILENO) { fwrite(b, 1, (size_t)n, stdout); return 0; }
    return sendall(fd, b, (size_t)n);
}

static int recvline(int fd, char *b, size_t cap) {
    size_t i = 0;
    while (i + 1 < cap) {
        char ch;
        ssize_t r = recv(fd, &ch, 1, 0);
        if (r <= 0) return -1;
        if (ch == '\n') break;
        if (ch != '\r') b[i++] = ch;
    }
    b[i] = 0;
    return (int)i;
}

static void mkdirs(const char *path) {
    char tmp[FS_MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s", path);
    char *start = strstr(tmp, ":/");
    for (char *p = start ? start + 2 : tmp; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    }
}

static int rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            char sub[FS_MAX_PATH];
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
                rm_rf(sub);
            }
            closedir(d);
        }
        return rmdir(path);
    }
    return unlink(path);
}

static void disable_sleep(int fd) {
    // Per-process: keep the console awake while this program runs.
    appletSetAutoSleepDisabled(true);
    appletSetMediaPlaybackState(true);
    appletSetIdleTimeDetectionExtension(AppletIdleTimeDetectionExtension_ExtendedUnsafe);
    // System-wide: auto-sleep plans to Never for handheld and TV.
    SetSysSleepSettings ss;
    if (R_SUCCEEDED(setsysGetSleepSettings(&ss))) {
        sendf(fd, "sleep settings were: flags=%u handheld=%d console=%d\n",
              ss.flags, ss.handheld_sleep_plan, ss.console_sleep_plan);
        ss.handheld_sleep_plan = SetSysHandheldSleepPlan_Never;
        ss.console_sleep_plan = SetSysConsoleSleepPlan_Never;
        Result rc = setsysSetSleepSettings(&ss);
        sendf(fd, "sleep settings -> Never: %s (0x%x)\n", R_SUCCEEDED(rc) ? "ok" : "failed", rc);
    }
}

// The auto-sleep plans as they are, or set to the two given (0..5 each, 5 is
// Never). NOSLEEP sets both to Never; this is the way back.
static void cmd_sleep(int fd, const char *arg) {
    SetSysSleepSettings ss;
    Result rc = setsysGetSleepSettings(&ss);
    if (R_FAILED(rc)) { sendf(fd, "ERR 0x%x\n", rc); return; }
    int h = -1, c = -1;
    if (sscanf(arg, "%d %d", &h, &c) != 2) {
        sendf(fd, "sleep settings: flags=%u handheld=%d console=%d\n",
              ss.flags, ss.handheld_sleep_plan, ss.console_sleep_plan);
        sendf(fd, "handheld: 0=1 min 1=3 2=5 3=10 4=30 5=never; console (TV): 0=1 h 1=2 2=3 3=6 4=12 5=never\n");
        return;
    }
    if (h < 0 || h > 5 || c < 0 || c > 5) { sendf(fd, "ERR a plan is 0..5\n"); return; }
    sendf(fd, "sleep settings were: flags=%u handheld=%d console=%d\n",
          ss.flags, ss.handheld_sleep_plan, ss.console_sleep_plan);
    ss.handheld_sleep_plan = h;
    ss.console_sleep_plan = c;
    rc = setsysSetSleepSettings(&ss);
    sendf(fd, "sleep settings -> handheld=%d console=%d: %s (0x%x)\n", h, c, R_SUCCEEDED(rc) ? "ok" : "failed", rc);
}

// The "name" of a sysmodule's toolbox.json, or nothing.
static const char *sys_name(u64 id, char *out, size_t cap) {
    char path[96], buf[512];
    out[0] = 0;
    snprintf(path, sizeof path, "sdmc:/atmosphere/contents/%016llX/toolbox.json", (unsigned long long)id);
    FILE *f = fopen(path, "rb");
    if (!f) return out;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    char *p = strstr(buf, "\"name\"");
    if (p && (p = strchr(p + 6, ':')) && (p = strchr(p, '"'))) {
        char *q = strchr(++p, '"');
        if (q) snprintf(out, cap, "%.*s", (int)(q - p), p);
    }
    return out;
}

static void ps_line(int fd, u64 id, const char *name) {
    u64 pid = 0;
    Result rc = pmdmntGetProcessId(&pid, id);
    if (R_SUCCEEDED(rc))
        sendf(fd, "%016llX pid %4llu  %s\n", (unsigned long long)id, (unsigned long long)pid, name);
    else
        sendf(fd, "%016llX not running (0x%x)  %s\n", (unsigned long long)id, rc, name);
}

// Which programs run, and under which process id: a few of the system's and every
// one with a folder in atmosphere/contents. boot2 starts the SD card's sysmodules
// before the HOME menu, so theirs are lower than qlaunch's; one started later (from
// an overlay, or by SYS) has a higher one.
static void cmd_ps(int fd) {
    static const struct { u64 id; const char *name; } known[] = {
        { 0x0100000000001000ULL, "qlaunch (HOME menu)" },
        { 0x010000000000000FULL, "nifm" },
        { 0x0100000000000012ULL, "bsdsockets" },
        { 0x0100000000000016ULL, "wlan" },
        { 0x0100000000000006ULL, "usb" },
    };
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) { sendf(fd, "ERR pm:dmnt 0x%x\n", rc); return; }
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) ps_line(fd, known[i].id, known[i].name);
    DIR *d = opendir("sdmc:/atmosphere/contents");
    if (d) {
        struct dirent *e;
        char name[64];
        while ((e = readdir(d))) {
            char *end;
            u64 id = strtoull(e->d_name, &end, 16);
            if (strlen(e->d_name) != 16 || *end) continue;
            ps_line(fd, id, sys_name(id, name, sizeof name));
        }
        closedir(d);
    }
    u64 app = 0, app_id = 0;
    if (R_SUCCEEDED(pmdmntGetApplicationProcessId(&app))) {
        pmdmntGetProgramId(&app_id, app);
        sendf(fd, "application: pid %llu, program %016llX\n", (unsigned long long)app, (unsigned long long)app_id);
    } else
        sendf(fd, "application: none\n");
    pmdmntExit();
}

// sys-botbase attaches hid's work buffer for virtual controllers at its first
// button press, and a sys-botbase that is stopped has not given it back: hid
// then keeps the dead process in memory, its 4.9 MB with it, and where the
// system's memory has less than that to spare its next start is refused
// (0x10801). hid numbers these sessions from 1 and answers "done" for one that
// is not there (hid:dbg 325 itself: libnx's call only lets go of this process's).
static void release_virtual_controllers(void) {
    Service hid;
    if (R_FAILED(smGetService(&hid, "hid:dbg"))) return;
    for (u64 id = 1; id <= 64; id++) serviceDispatchIn(&hid, 325, id);
    serviceClose(&hid);
}

// A sysmodule of the SD card (atmosphere/contents/<id>/exefs.nsp) looked at,
// stopped, started or restarted, as ovlSysmodules does it: sys-botbase or sys-ftpd
// back without a reboot. Nothing of the system's own can be named.
static void cmd_sys(int fd, const char *arg) {
    char op[16] = "", path[96];
    unsigned long long id = 0;
    struct stat st;
    if (sscanf(arg, "%15s %llx", op, &id) != 2) { sendf(fd, "ERR usage: SYS <status|start|stop|restart> <program id>\n"); return; }
    bool stop = !strcmp(op, "stop") || !strcmp(op, "restart");
    bool start = !strcmp(op, "start") || !strcmp(op, "restart");
    if (!stop && !start && strcmp(op, "status")) { sendf(fd, "ERR usage: SYS <status|start|stop|restart> <program id>\n"); return; }
    snprintf(path, sizeof path, "sdmc:/atmosphere/contents/%016llX/exefs.nsp", id);
    if (stat(path, &st)) { sendf(fd, "ERR no %s: only the SD card's sysmodules\n", path); return; }
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) { sendf(fd, "ERR pm:dmnt 0x%x\n", rc); return; }
    rc = pmshellInitialize();
    if (R_FAILED(rc)) { sendf(fd, "ERR pm:shell 0x%x\n", rc); pmdmntExit(); return; }
    u64 pid = 0;
    bool running = R_SUCCEEDED(pmdmntGetProcessId(&pid, id));
    if (running) sendf(fd, "%016llX runs as pid %llu\n", id, (unsigned long long)pid);
    else sendf(fd, "%016llX is not running\n", id);
    if (stop && running) {
        rc = pmshellTerminateProgram(id);
        sendf(fd, "stop: %s (0x%x)\n", R_SUCCEEDED(rc) ? "ok" : "failed", rc);
        for (int i = 0; i < 50 && (running = R_SUCCEEDED(pmdmntGetProcessId(&pid, id))); i++)
            svcSleepThread(100 * 1000 * 1000);
        if (running) sendf(fd, "still running as pid %llu\n", (unsigned long long)pid);
        else if (id == 0x430000000000000BULL) release_virtual_controllers();
    }
    if (start && !running) {
        NcmProgramLocation loc = { .program_id = id, .storageID = NcmStorageId_None };
        rc = pmshellLaunchProgram(0, &loc, &pid);
        sendf(fd, "start: %s (0x%x), pid %llu\n", R_SUCCEEDED(rc) ? "ok" : "failed", rc, (unsigned long long)pid);
    }
    pmshellExit();
    pmdmntExit();
}

// What the system's, the application's and the applets' processes may use and do
// use (Atmosphere's pm:dmnt 65001). The system's memory is what a sysmodule's
// start comes out of: LimitReached (0x10801) from SYS start is this one full.
static void cmd_limits(int fd) {
    static const char *groups[] = { "system", "application", "applet" };
    static const char *resources[] = { "memory", "threads", "events", "transfer memories", "sessions" };
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) { sendf(fd, "ERR pm:dmnt 0x%x\n", rc); return; }
    for (u32 g = 0; g < 3; g++) {
        for (u32 r = 0; r < 5; r++) {
            struct { u32 group; u32 resource; } in = { g, r };
            struct { s64 cur; s64 lim; } out = { 0, 0 };
            rc = serviceDispatchInOut(pmdmntGetServiceSession(), 65001, in, out);
            if (R_FAILED(rc))
                sendf(fd, "%s %s: ? (0x%x)\n", groups[g], resources[r], rc);
            else if (r == 0)
                sendf(fd, "%s memory: %lld KB of %lld KB in use, %lld KB free\n", groups[g],
                      (long long)(out.cur >> 10), (long long)(out.lim >> 10), (long long)((out.lim - out.cur) >> 10));
            else
                sendf(fd, "%s %s: %lld of %lld\n", groups[g], resources[r], (long long)out.cur, (long long)out.lim);
        }
    }
    pmdmntExit();
}

// The wireless off for the seconds given (1..30) and on again, with no word
// from the PC in between: what a dropped Wi-Fi does to everything that listens
// on the console (each must make its listener anew), and how soon each is back.
static void cmd_netdown(int fd, const char *arg) {
    int secs = atoi(arg);
    if (secs < 1) secs = 1;
    if (secs > 30) secs = 30;
    Result rc = nifmInitialize(NifmServiceType_Admin);
    if (R_FAILED(rc)) { sendf(fd, "ERR nifm:a 0x%x\n", rc); return; }
    sendf(fd, "OK wireless off for %d s\n", secs);
    svcSleepThread(300 * 1000 * 1000);
    rc = nifmSetWirelessCommunicationEnabled(false);
    printf("wireless off: 0x%x\n", rc);
    consoleUpdate(NULL);
    svcSleepThread((u64)secs * 1000 * 1000 * 1000);
    for (int i = 0; i < 20; i++) {
        rc = nifmSetWirelessCommunicationEnabled(true);
        printf("wireless on: 0x%x\n", rc);
        consoleUpdate(NULL);
        if (R_SUCCEEDED(rc)) break;
        svcSleepThread(1000 * 1000 * 1000);
    }
    nifmExit();
}

// The newest entries of the system's play log (pdm): starts and ends of applets
// and applications, changes of power state (boot, sleep, wake) and of handheld/TV,
// each with the user clock's time and the steady clock's seconds. With "now" on
// the first line the steady seconds say how long ago each was.
static void cmd_events(int fd, const char *arg) {
    static PdmPlayEvent ev[32];
    int want = atoi(arg);
    if (want <= 0) want = 60;
    Result rc = pdmqryInitialize();
    if (R_FAILED(rc)) { sendf(fd, "ERR pdm:qry 0x%x\n", rc); return; }
    s32 total = 0, first = 0, last = 0;
    rc = pdmqryGetAvailablePlayEventRange(&total, &first, &last);
    if (R_FAILED(rc)) { sendf(fd, "ERR range 0x%x\n", rc); pdmqryExit(); return; }
    u64 now = 0;
    TimeSteadyClockTimePoint tp = {0};
    timeGetCurrentTime(TimeType_UserSystemClock, &now);
    timeGetStandardSteadyClockTimePoint(&tp);
    sendf(fd, "now: user=%llu steady=%lld; entries %d..%d (%d)\n",
          (unsigned long long)now, (long long)tp.time_point, first, last, total);
    s32 at = last - want + 1;
    if (at < first) at = first;
    while (at <= last) {
        s32 got = 0;
        rc = pdmqryQueryPlayEvent(at, ev, 32, &got);
        if (R_FAILED(rc)) sendf(fd, "ERR query 0x%x at %d\n", rc, at);
        if (R_FAILED(rc) || got <= 0) break;
        for (s32 i = 0; i < got; i++) {
            const PdmPlayEvent *e = &ev[i];
            char what[96];
            switch (e->play_event_type) {
            case PdmPlayEventType_Applet:
                snprintf(what, sizeof what, "applet %08x%08x id=%u event=%u",
                         e->event_data.applet.program_id[0], e->event_data.applet.program_id[1],
                         e->event_data.applet.applet_id, e->event_data.applet.event_type);
                break;
            case PdmPlayEventType_Account:
                snprintf(what, sizeof what, "account type=%u", e->event_data.account.type);
                break;
            case PdmPlayEventType_PowerStateChange:
                snprintf(what, sizeof what, "power %u", e->event_data.power_state_change.value);
                break;
            case PdmPlayEventType_OperationModeChange:
                snprintf(what, sizeof what, "mode %u", e->event_data.operation_mode_change.value);
                break;
            default:
                snprintf(what, sizeof what, "type %u", e->play_event_type);
                break;
            }
            sendf(fd, "%d user=%llu steady=%llu %s\n", at + i, (unsigned long long)e->timestamp_user,
                  (unsigned long long)e->timestamp_steady, what);
        }
        at += got;
    }
    pdmqryExit();
}

static void sysinfo(int fd) {
    SetSysFirmwareVersion fw;
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
        sendf(fd, "firmware: %s (%u.%u.%u)\n", fw.display_version, fw.major, fw.minor, fw.micro);
    u64 ams = 0;
    if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &ams)))
        sendf(fd, "atmosphere: %u.%u.%u (target fw %u.%u.%u)\n",
              (unsigned)((ams >> 56) & 0xff), (unsigned)((ams >> 48) & 0xff), (unsigned)((ams >> 40) & 0xff),
              (unsigned)((ams >> 24) & 0xff), (unsigned)((ams >> 16) & 0xff), (unsigned)((ams >> 8) & 0xff));
    u64 emummc = 0;
    if (R_SUCCEEDED(splGetConfig((SplConfigItem)65007, &emummc)))
        sendf(fd, "exosphere is_emummc: %llu\n", (unsigned long long)emummc);
    u64 hw = 0;
    if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &hw)))
        sendf(fd, "hardware type: %llu (0=Icosa 1=Copper 2=Hoag 3=Iowa 4=Calcio 5=Aula/OLED)\n", (unsigned long long)hw);
    sendf(fd, "applet type: %d (0=Application/full memory, else applet)\n", (int)appletGetAppletType());
    u64 tot = 0, used = 0;
    svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    sendf(fd, "process memory: total %llu MB, used %llu MB\n", (unsigned long long)(tot >> 20), (unsigned long long)(used >> 20));
    struct statvfs sv;
    if (statvfs("sdmc:/", &sv) == 0) {
        unsigned long long bs = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
        sendf(fd, "sdmc: total %llu MB, free %llu MB\n",
              (unsigned long long)(sv.f_blocks * bs >> 20), (unsigned long long)(sv.f_bavail * bs >> 20));
    }
    char ip[32];
    u32 a = gethostid();
    inet_ntop(AF_INET, &a, ip, sizeof ip);
    sendf(fd, "ip: %s port %d\n", ip, PORT);
    sendf(fd, "up: %llu s since power-on\n", (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000000ULL));
    sendf(fd, "restart: REBOOT is refused, REBOOT FORCE restarts (what boots then is not Atmosphere's to say)\n");
    if (R_SUCCEEDED(psmInitialize())) {
        u32 pct = 0;
        PsmChargerType ch = PsmChargerType_Unconnected;
        psmGetBatteryChargePercentage(&pct);
        psmGetChargerType(&ch);
        sendf(fd, "battery: %u%%, charger %d (0=none 1=enough power 2=low power 3=not supported)\n", pct, (int)ch);
        psmExit();
    }
    if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
        NifmInternetConnectionType type = NifmInternetConnectionType_WiFi;
        NifmInternetConnectionStatus status = NifmInternetConnectionStatus_ConnectingUnknown1;
        u32 strength = 0;
        Result rc = nifmGetInternetConnectionStatus(&type, &strength, &status);
        if (R_SUCCEEDED(rc))
            sendf(fd, "network: %s, signal %u of 3, status %d (4=connected)\n",
                  type == NifmInternetConnectionType_WiFi ? "Wi-Fi" : "wired", strength, (int)status);
        else
            sendf(fd, "network: no connection (0x%x)\n", rc);
        nifmExit();
    }
    SetSysSleepSettings ss;
    if (R_SUCCEEDED(setsysGetSleepSettings(&ss)))
        sendf(fd, "auto-sleep: handheld plan %d, console plan %d (5=never; SLEEP sets them)\n",
              ss.handheld_sleep_plan, ss.console_sleep_plan);
}

static void cmd_list(int fd, const char *path) {
    DIR *d = opendir(path);
    if (!d) { sendf(fd, "ERR %d %s\nEND\n", errno, strerror(errno)); return; }
    struct dirent *e;
    char sub[FS_MAX_PATH];
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(sub, &st) == 0)
            sendf(fd, "%c %12lld %s\n", S_ISDIR(st.st_mode) ? 'd' : 'f', (long long)st.st_size, e->d_name);
        else
            sendf(fd, "? %12d %s\n", 0, e->d_name);
    }
    closedir(d);
    sendf(fd, "END\n");
}

// The file from `offset` on, which must be where it ends now: a transfer cut
// short resumes rather than starting again. Offset 0 makes a new file.
static int cmd_put(int fd, const char *path, long long size, long long offset) {
    mkdirs(path);
    FILE *f = fopen(path, offset ? "r+b" : "wb");
    if (!f) { sendf(fd, "ERR %d %s\n", errno, strerror(errno)); return 0; }
    if (offset) {
        fseek(f, 0, SEEK_END);
        long long have = ftell(f);
        if (have != offset || fseek(f, offset, SEEK_SET)) {
            fclose(f);
            sendf(fd, "ERR the file is %lld bytes, not %lld\n", have, offset);
            return 0;
        }
    }
    setvbuf(f, NULL, _IONBF, 0);
    sendf(fd, "READY\n");
    long long left = size;
    int ok = 1;
    while (left > 0) {
        size_t want = left > BUFSZ ? BUFSZ : (size_t)left;
        size_t got = 0;
        while (got < want) {
            ssize_t r = recv(fd, g_io + got, want - got, 0);
            if (r <= 0) { ok = 0; break; }
            got += (size_t)r;
        }
        if (!ok) break;
        if (fwrite(g_io, 1, got, f) != got) { ok = 0; break; }
        left -= (long long)got;
    }
    fclose(f);
    if (ok) { sendf(fd, "OK %lld\n", size); return 0; }
    // The peer may still be sending this file: whatever follows is not a
    // command, so the connection ends here rather than reading it as ones.
    sendf(fd, "ERR write/recv failed at %lld\n", size - left);
    return -1;
}

static void cmd_get(int fd, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { sendf(fd, "ERR %d %s\n", errno, strerror(errno)); return; }
    fseek(f, 0, SEEK_END);
    long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    sendf(fd, "SIZE %lld\n", sz);
    size_t n;
    while ((n = fread(g_io, 1, BUFSZ, f)) > 0)
        if (sendall(fd, g_io, n)) break;
    fclose(f);
}

static void handle(int fd) {
    char line[FS_MAX_PATH + 64];
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    while (recvline(fd, line, sizeof line) >= 0) {
        char *arg = strchr(line, ' ');
        if (arg) *arg++ = 0; else arg = (char *)"";
        printf("> %s %s\n", line, arg);
        consoleUpdate(NULL);
        if (!strcmp(line, "INFO")) { sysinfo(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "NOSLEEP")) { disable_sleep(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "SLEEP")) { cmd_sleep(fd, arg); sendf(fd, "END\n"); }
        else if (!strcmp(line, "PS")) { cmd_ps(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "SYS")) { cmd_sys(fd, arg); sendf(fd, "END\n"); }
        else if (!strcmp(line, "LIMITS")) { cmd_limits(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "NETDOWN")) { cmd_netdown(fd, arg); return; }
        else if (!strcmp(line, "EVENTS")) { cmd_events(fd, arg); sendf(fd, "END\n"); }
        else if (!strcmp(line, "LIST")) cmd_list(fd, *arg ? arg : "sdmc:/");
        else if (!strcmp(line, "PUT")) {
            char *p = strchr(arg, ' ');
            if (!p) { sendf(fd, "ERR usage: PUT <size> <path>\n"); continue; }
            *p++ = 0;
            if (cmd_put(fd, p, atoll(arg), 0)) return;
        }
        else if (!strcmp(line, "APPEND")) {
            // APPEND <offset> <size> <path>: `size` more bytes after `offset`.
            char *s = strchr(arg, ' ');
            char *p = s ? strchr(s + 1, ' ') : NULL;
            if (!p) { sendf(fd, "ERR usage: APPEND <offset> <size> <path>\n"); continue; }
            *s++ = 0; *p++ = 0;
            if (cmd_put(fd, p, atoll(s), atoll(arg))) return;
        }
        else if (!strcmp(line, "GET")) cmd_get(fd, arg);
        else if (!strcmp(line, "DEL")) { int r = rm_rf(arg); sendf(fd, r ? "ERR %d\n" : "OK\n", errno); }
        else if (!strcmp(line, "MKDIR")) { mkdirs(arg); int r = mkdir(arg, 0777); sendf(fd, (r && errno != EEXIST) ? "ERR %d\n" : "OK\n", errno); }
        else if (!strcmp(line, "MOVE")) {
            char *p = strchr(arg, ' ');
            if (!p) { sendf(fd, "ERR usage: MOVE <from> <to>\n"); continue; }
            *p++ = 0; mkdirs(p);
            int r = rename(arg, p);
            sendf(fd, r ? "ERR %d\n" : "OK\n", errno);
        }
        else if (!strcmp(line, "LAUNCH")) {
            char *p = strchr(arg, ' ');
            if (p) *p++ = 0;
            snprintf(g_next, sizeof g_next, "%s", arg);
            snprintf(g_next_args, sizeof g_next_args, "%s%s%s", arg, p ? " " : "", p ? p : "");
            sendf(fd, "OK launching %s\n", g_next);
            g_quit = true;
            return;
        }
        else if (!strcmp(line, "REBOOT")) {
            // A restart from software is the hardware's reset. What boots after it is up to the
            // console: on 2 Dec 2026 a modchipped OLED came back in its stock firmware, where nothing
            // of the custom firmware runs and no tool on the PC reaches it; it took its owner's hand.
            if (strcmp(arg, "FORCE")) {
                sendf(fd, "ERR not restarted: after a restart from software the console may boot its stock "
                          "firmware, with no way back in from the PC. REBOOT FORCE restarts it all the same\n");
                continue;
            }
            sendf(fd, "OK rebooting\n");
            spsmInitialize();
            spsmShutdown(true);
        }
        else if (!strcmp(line, "QUIT")) { sendf(fd, "OK\n"); g_quit = true; return; }
        else if (!strcmp(line, "BYE")) { sendf(fd, "OK\n"); return; }
        else { sendf(fd, "ERR unknown command\n"); return; }
    }
}

static int make_listener(void) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return -1;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(srv, (struct sockaddr *)&sa, sizeof sa) || listen(srv, 4)) {
        printf("bind/listen failed: %d\n", errno);
        close(srv);
        return -1;
    }
    fcntl(srv, F_SETFL, fcntl(srv, F_GETFL, 0) | O_NONBLOCK);
    return srv;
}

int main(int argc, char **argv) {
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    setsysInitialize();
    splInitialize();
    socketInitialize(&s_sockcfg);
    int nxl = nxlinkStdio();

    printf("nxdev - Switch dev helper (port %d)\n\n", PORT);
    disable_sleep(STDOUT_FILENO);
    sysinfo(STDOUT_FILENO);
    printf("nxlink stdio: %s\n", nxl >= 0 ? "connected" : "not connected");
    printf("\nWaiting for PC commands. Press + to exit.\n");
    consoleUpdate(NULL);

    int srv = make_listener();
    u64 frame = 0, t0 = armGetSystemTick(), made = t0;

    while (appletMainLoop() && !g_quit) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        int c = srv >= 0 ? accept(srv, NULL, NULL) : -1;
        if (c >= 0) {
            fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) & ~O_NONBLOCK);
            struct timeval tv = { .tv_sec = 120, .tv_usec = 0 };
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            printf("client connected\n");
            consoleUpdate(NULL);
            handle(c);
            close(c);
            printf("client done\n");
            made = armGetSystemTick();
        } else if (srv < 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            printf("listener error %d, recreating\n", errno);
            if (srv >= 0) close(srv);
            svcSleepThread(500 * 1000 * 1000);
            srv = make_listener();
            made = armGetSystemTick();
        } else if (armTicksToNs(armGetSystemTick() - made) >= 30ULL * 1000 * 1000 * 1000) {
            // A listener left dead by the Wi-Fi's going and coming back says nothing: accept goes on
            // answering "nothing yet" (2 Dec: the port stayed shut for good). A new one every 30 s.
            close(srv);
            srv = make_listener();
            made = armGetSystemTick();
        }
        // Heartbeat in the top-right corner so a frozen app is visible in screenshots.
        u64 secs = armTicksToNs(armGetSystemTick() - t0) / 1000000000ULL;
        printf("\x1b[s\x1b[1;56H[up %5llus f%7llu]\x1b[u", (unsigned long long)secs, (unsigned long long)++frame);
        consoleUpdate(NULL);
        svcSleepThread(16 * 1000 * 1000);
    }
    close(srv);
    if (g_next[0]) envSetNextLoad(g_next, g_next_args);
    socketExit();
    splExit();
    setsysExit();
    consoleExit(NULL);
    return 0;
}
