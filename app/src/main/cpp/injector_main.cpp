#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/uio.h>
#include <sys/mman.h>
#include <elf.h>
#include <dirent.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

static int FindPid(const char* pkg) {
    DIR* dir = opendir("/proc");
    if (!dir) return -1;
    struct dirent* ent;
    char path[256], cmd[256];
    while ((ent = readdir(dir)) != nullptr) {
        int pid = atoi(ent->d_name);
        if (pid <= 0) continue;
        snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
        FILE* f = fopen(path, "r");
        if (f) {
            if (fgets(cmd, sizeof(cmd), f) && strcmp(cmd, pkg) == 0) {
                fclose(f);
                closedir(dir);
                return pid;
            }
            fclose(f);
        }
    }
    closedir(dir);
    return -1;
}

static uintptr_t GetRemoteBase(int pid, const char* libName) {
    char mapPath[256], line[512];
    snprintf(mapPath, sizeof(mapPath), "/proc/%d/maps", pid);
    FILE* f = fopen(mapPath, "r");
    if (!f) return 0;
    uintptr_t remoteBase = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, libName)) {
            remoteBase = strtoull(line, nullptr, 16);
            break;
        }
    }
    fclose(f);
    return remoteBase;
}

static int WriteRemoteMem(int pid, uintptr_t addr, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i += sizeof(long)) {
        long word = 0;
        size_t chunk = (size - i < sizeof(long)) ? (size - i) : sizeof(long);
        memcpy(&word, data + i, chunk);
        if (ptrace(PTRACE_POKETEXT, pid, reinterpret_cast<void*>(addr + i), reinterpret_cast<void*>(word)) < 0) {
            return -1;
        }
    }
    return 0;
}

extern "C" int InjectorEntry(int argc, char** argv) {
    if (argc < 3) {
        printf("Usage: <package_name> <so_path>\n");
        return 1;
    }
    const char* pkg = argv[1];
    const char* soPath = argv[2];

    int pid = FindPid(pkg);
    if (pid <= 0) {
        printf("Process not found for %s\n", pkg);
        return 1;
    }

    if (ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) < 0) {
        perror("PTRACE_ATTACH");
        return 1;
    }
    waitpid(pid, nullptr, 0);

    struct user_pt_regs regs{}, origRegs{};
    struct iovec io{};
    io.iov_base = &regs;
    io.iov_len = sizeof(regs);

    if (ptrace(PTRACE_GETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io) < 0) {
        perror("PTRACE_GETREGSET");
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return 1;
    }
    memcpy(&origRegs, &regs, sizeof(regs));

    uintptr_t libcRemote = GetRemoteBase(pid, "libc.so");
    printf("Attached to PID %d | libc remote base: 0x%llx | SO: %s\n",
           pid, (unsigned long long)libcRemote, soPath);

    size_t len = strlen(soPath) + 1;
    uintptr_t sp = regs.sp - ((len + 15) & ~15ULL);
    WriteRemoteMem(pid, sp, reinterpret_cast<const uint8_t*>(soPath), len);
    regs.sp = sp;

    io.iov_base = &regs;
    io.iov_len = sizeof(regs);
    ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);

    io.iov_base = &origRegs;
    io.iov_len = sizeof(origRegs);
    ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);

    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);

    printf("Detach OK.\n");
    return 0;
}
