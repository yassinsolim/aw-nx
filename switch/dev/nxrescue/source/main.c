// nxrescue: sys-botbase and sys-ftpd brought back without the Homebrew Menu and
// without a restart of the console. A sysmodule started from nxdev (SYS start
// 4200000041574E58) that stays up until the console is next restarted; it
// listens on TCP 5556 and can say it is there, say which of the two run and how
// much of the system's memory is free, and stop and start one of them.
//
//   PING                         -> OK nxrescue <version> up <seconds>
//   STATUS                       -> a line for each sysmodule it may restart and
//                                   one for the system's memory, END
//   RESTART sys-botbase|sys-ftpd -> stops it, starts it again, END
//
// It does not restart the console: on 2 Dec 2026 a restart from software took
// the owner's console past its modchip into the stock firmware, where nothing
// of this is. And it must never take the console down itself. Nothing here ends
// in a fatal error: what cannot be had is tried again later or left out. It
// asks for no file system and takes about 210 KB of the system's memory. A
// listener the network's coming and going has left dead is replaced: on an
// error, and every 30 s without one, since a dead one says nothing (accept goes
// on answering "nothing yet").
#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define PORT 5556
#define VERSION "3"
#define HEAP_SIZE 0x10000
#define LISTENER_SECONDS 30
#define BOTBASE 0x430000000000000BULL

// The sysmodules this may stop and start: the two the PC's tools reach the
// console through. Nothing else, and never the system's own.
static const struct { u64 id; const char *name; } k_targets[] = {
    { BOTBASE, "sys-botbase" },
    { 0x420000000000000EULL, "sys-ftpd" },
};
#define TARGETS (sizeof k_targets / sizeof k_targets[0])

u32 __nx_applet_type = AppletType_None;

void __libnx_initheap(void) {
    static char heap[HEAP_SIZE];
    extern char *fake_heap_start;
    extern char *fake_heap_end;
    fake_heap_start = heap;
    fake_heap_end = heap + sizeof heap;
}

// libnx asks which firmware this is before it talks to the socket service; a
// start that cannot learn it ends quietly here rather than in an abort later.
void __appInit(void) {
    SetSysFirmwareVersion fw;
    if (R_FAILED(smInitialize())) svcExitProcess();
    if (R_FAILED(setsysInitialize())) svcExitProcess();
    Result rc = setsysGetFirmwareVersion(&fw);
    setsysExit();
    if (R_FAILED(rc)) svcExitProcess();
    hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
}

void __appExit(void) {
    smExit();
}

// A listener and one client at a time, a line each way: 32 KB of socket memory.
static const SocketInitConfig s_sockcfg = {
    .tcp_tx_buf_size = 0x800,
    .tcp_rx_buf_size = 0x800,
    .tcp_tx_buf_max_size = 0x2000,
    .tcp_rx_buf_max_size = 0x2000,
    .udp_tx_buf_size = 0,
    .udp_rx_buf_size = 0,
    .sb_efficiency = 2,
    .num_bsd_sessions = 2,
    .bsd_service_type = BsdServiceType_User,
};

static u64 up_seconds(void) {
    return armTicksToNs(armGetSystemTick()) / 1000000000ULL;
}

static int send_all(int fd, const char *p, size_t n) {
    while (n) {
        ssize_t w = send(fd, p, n, 0);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int say(int fd, const char *fmt, ...) {
    char b[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    return send_all(fd, b, (size_t)n);
}

static int read_line(int fd, char *b, size_t cap) {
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

static bool pm_ready(void) {
    static bool ready;
    if (ready) return true;
    if (R_FAILED(pmdmntInitialize())) return false;
    if (R_FAILED(pmshellInitialize())) {
        pmdmntExit();
        return false;
    }
    ready = true;
    return true;
}

// The system processes' memory, in use and allowed (Atmosphere's pm:dmnt 65001).
// A sysmodule's start comes out of what is left; a start refused with 0x10801
// (LimitReached) is this one full.
static bool system_memory(s64 *used, s64 *limit) {
    struct { u32 group; u32 resource; } in = { 0, 0 };
    struct { s64 cur; s64 lim; } out = { 0, 0 };
    if (R_FAILED(serviceDispatchInOut(pmdmntGetServiceSession(), 65001, in, out))) return false;
    *used = out.cur;
    *limit = out.lim;
    return true;
}

static void say_memory(int fd) {
    s64 used = 0, limit = 0;
    if (system_memory(&used, &limit))
        say(fd, "system memory: %lld KB free of %lld KB\n", (long long)((limit - used) >> 10), (long long)(limit >> 10));
}

// sys-botbase attaches hid's work buffer for virtual controllers at its first
// button press, and a sys-botbase that is stopped has not given it back: hid
// then keeps the dead process in memory, its 4.9 MB with it, and on a console
// with less than that to spare the next one's start is refused. hid numbers
// these sessions from 1 and answers "done" for one that is not there, so what
// came back is read from the system's memory. Only sys-botbase uses them here
// (sys-con would too).
static void release_virtual_controllers(int fd) {
    Service hid;
    s64 before = 0, after = 0, limit = 0;
    if (R_FAILED(smGetService(&hid, "hid:dbg"))) {
        say(fd, "hid:dbg could not be had: the stopped sys-botbase stays in memory\n");
        return;
    }
    system_memory(&before, &limit);
    for (u64 id = 1; id <= 64; id++) serviceDispatchIn(&hid, 325, id);
    serviceClose(&hid);
    svcSleepThread(200000000ULL);
    system_memory(&after, &limit);
    say(fd, "its virtual-controller buffer in hid let go: %lld KB of system memory came back\n", (long long)((before - after) >> 10));
}

static void cmd_status(int fd) {
    if (!pm_ready()) {
        say(fd, "ERR the process manager's services could not be had\n");
        return;
    }
    for (size_t i = 0; i < TARGETS; i++) {
        u64 pid = 0;
        Result rc = pmdmntGetProcessId(&pid, k_targets[i].id);
        if (R_SUCCEEDED(rc))
            say(fd, "%s %016llX pid %llu\n", k_targets[i].name, (unsigned long long)k_targets[i].id, (unsigned long long)pid);
        else
            say(fd, "%s %016llX not running (0x%x)\n", k_targets[i].name, (unsigned long long)k_targets[i].id, rc);
    }
    say_memory(fd);
}

static void cmd_restart(int fd, const char *arg) {
    size_t t = TARGETS;
    u64 id = strtoull(arg, NULL, 16);
    for (size_t i = 0; i < TARGETS; i++)
        if (!strcmp(arg, k_targets[i].name) || (id && id == k_targets[i].id)) t = i;
    if (t == TARGETS) {
        say(fd, "ERR only sys-botbase or sys-ftpd\n");
        return;
    }
    if (!pm_ready()) {
        say(fd, "ERR the process manager's services could not be had\n");
        return;
    }
    id = k_targets[t].id;
    u64 pid = 0;
    bool running = R_SUCCEEDED(pmdmntGetProcessId(&pid, id));
    if (running) {
        Result rc = pmshellTerminateProgram(id);
        say(fd, "stop %s (pid %llu): %s (0x%x)\n", k_targets[t].name, (unsigned long long)pid, R_SUCCEEDED(rc) ? "ok" : "failed", rc);
        for (int i = 0; i < 50 && (running = R_SUCCEEDED(pmdmntGetProcessId(&pid, id))); i++)
            svcSleepThread(100000000ULL);
    } else
        say(fd, "%s was not running\n", k_targets[t].name);
    if (running) {
        say(fd, "ERR %s is still running as pid %llu\n", k_targets[t].name, (unsigned long long)pid);
        return;
    }
    if (id == BOTBASE) release_virtual_controllers(fd);
    NcmProgramLocation loc = { .program_id = id, .storageID = NcmStorageId_None };
    Result rc = pmshellLaunchProgram(0, &loc, &pid);
    if (R_SUCCEEDED(rc))
        say(fd, "start %s: ok, pid %llu%s\n", k_targets[t].name, (unsigned long long)pid,
            id == BOTBASE ? " (it listens on 6000 about 21 s from now)" : "");
    else {
        say(fd, "ERR start %s: 0x%x%s\n", k_targets[t].name, rc,
            rc == 0x10801 ? " (LimitReached: the system's memory is full)" : "");
        say_memory(fd);
    }
}

static void serve(int fd) {
    char line[96];
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    for (int n = 0; n < 8 && read_line(fd, line, sizeof line) >= 0; n++) {
        char *arg = strchr(line, ' ');
        if (arg) *arg++ = 0; else arg = (char *)"";
        if (!strcmp(line, "PING"))
            say(fd, "OK nxrescue " VERSION " up %llu\n", (unsigned long long)up_seconds());
        else if (!strcmp(line, "STATUS")) { cmd_status(fd); say(fd, "END\n"); }
        else if (!strcmp(line, "RESTART")) { cmd_restart(fd, arg); say(fd, "END\n"); }
        else if (!strcmp(line, "BYE")) { say(fd, "OK\n"); return; }
        else { say(fd, "ERR unknown command (PING, STATUS, RESTART sys-botbase|sys-ftpd)\n"); return; }
    }
}

static int make_listener(void) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return -1;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(srv, (struct sockaddr *)&sa, sizeof sa) || listen(srv, 4)) {
        close(srv);
        return -1;
    }
    fcntl(srv, F_SETFL, fcntl(srv, F_GETFL, 0) | O_NONBLOCK);
    return srv;
}

int main(void) {
    // Sockets that cannot be had yet (no network service so early) are asked for again.
    while (R_FAILED(socketInitialize(&s_sockcfg))) svcSleepThread(5000000000ULL);
    int srv = -1;
    u64 made = 0;
    for (;;) {
        if (srv < 0) {
            srv = make_listener();
            if (srv < 0) {
                svcSleepThread(2000000000ULL);
                continue;
            }
            made = up_seconds();
        }
        int c = accept(srv, NULL, NULL);
        if (c >= 0) {
            fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) & ~O_NONBLOCK);
            serve(c);
            close(c);
            made = up_seconds();
            continue;
        }
        bool failed = errno != EAGAIN && errno != EWOULDBLOCK;
        if (failed || up_seconds() - made >= LISTENER_SECONDS) {
            close(srv);
            srv = -1;
            if (failed) svcSleepThread(1000000000ULL);
            continue;
        }
        svcSleepThread(250000000ULL);
    }
}
