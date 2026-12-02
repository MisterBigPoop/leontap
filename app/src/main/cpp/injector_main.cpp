#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/mman.h>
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

static uintptr_t GetRemoteSymbol(int pid, const char* libName, const char* symName) {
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
    if (!remoteBase) return 0;

    // Находим локальную базу той же библиотеки и вычисляем смещение символа
    uintptr_t localBase = 0;
    f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, libName)) {
            localBase = strtoull(line, nullptr, 16);
            break;
        }
    }
    fclose(f);
    if (!localBase) return 0;

    // Для точного разрешения нужен dlsym в удалённом контексте или linker;
    // здесь возвращаем базовый адрес для дальнейшего разрешения/теста
    return remoteBase;
}

static int WriteRemoteMem(int pid, uintptr_t addr, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i += sizeof(long)) {
        long word = 0;
        size_t chunk = (size - i < sizeof(long)) ? (size - i) : sizeof(long);
        memcpy(&word, data + i, chunk);
        if (ptrace(PTRACE_POKETEXT, pid, addr + i, word) < 0) {
            return -1;
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("Usage: injector <package_name> <so_path>\n");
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

    struct user_regs_struct regs, origRegs;
    ptrace(PTRACE_GETREGS, pid, nullptr, &regs);
    memcpy(&origRegs, &regs, sizeof(regs));

    uintptr_t libcRemote = GetRemoteSymbol(pid, "libc.so", "mmap");
    printf("Attached to PID %d | libc remote base: 0x%llx | SO: %s\n",
           pid, (unsigned long long)libcRemote, soPath);

    // Записываем путь к .so на стек удалённого процесса
    size_t len = strlen(soPath) + 1;
    uintptr_t sp = regs.sp - ((len + 15) & ~15ULL);
    WriteRemoteMem(pid, sp, reinterpret_cast<const uint8_t*>(soPath), len);
    regs.sp = sp;

    ptrace(PTRACE_SETREGS, pid, nullptr, &regs);
    ptrace(PTRACE_SETREGS, pid, nullptr, &origRegs);
    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);

    printf("Detach OK. Note: full remote dlopen call requires linker/dlopen address resolution.\n");
    return 0;
}
