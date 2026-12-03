#include <jni.h>
#include <fcntl.h>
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
#include <cerrno>
#include <string>
#include <sstream>

static int FindPid(const char* pkg) {
    DIR* dir = opendir("/proc");
    if (!dir) return -1;
    struct dirent* ent;
    char path[256], cmd[256];
    size_t pkgLen = strlen(pkg);

    while ((ent = readdir(dir)) != nullptr) {
        int pid = atoi(ent->d_name);
        if (pid <= 0) continue;

        snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;

        memset(cmd, 0, sizeof(cmd));
        ssize_t n = read(fd, cmd, sizeof(cmd) - 1);
        close(fd);

        if (n > 0) {
            if (strcmp(cmd, pkg) == 0 ||
                (static_cast<size_t>(n) >= pkgLen &&
                 strncmp(cmd, pkg, pkgLen) == 0 &&
                 (cmd[pkgLen] == '\0' || cmd[pkgLen] == ':'))) {
                closedir(dir);
                return pid;
            }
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

static std::string RunInjectorCore(const char* pkg, const char* soPath, std::ostringstream& out) {
    int pid = FindPid(pkg);
    if (pid <= 0) {
        out << "Process not found for " << pkg << "\n";
        return out.str();
    }

    if (ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) < 0) {
        out << "PTRACE_ATTACH failed: " << strerror(errno) << "\n";
        return out.str();
    }
    waitpid(pid, nullptr, 0);

    struct user_pt_regs regs{}, origRegs{};
    struct iovec io{};
    io.iov_base = &regs;
    io.iov_len = sizeof(regs);

    if (ptrace(PTRACE_GETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io) < 0) {
        out << "PTRACE_GETREGSET failed: " << strerror(errno) << "\n";
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return out.str();
    }
    memcpy(&origRegs, &regs, sizeof(regs));

    uintptr_t libcRemote = GetRemoteBase(pid, "libc.so");
    uintptr_t il2cppRemote = GetRemoteBase(pid, "libil2cpp.so");
    out << "Attached to PID " << pid
        << " | libc: 0x" << std::hex << libcRemote
        << " | il2cpp: 0x" << il2cppRemote << std::dec << "\n";

    size_t len = strlen(soPath) + 1;
    uintptr_t sp = regs.sp - ((len + 15) & ~15ULL);
    if (WriteRemoteMem(pid, sp, reinterpret_cast<const uint8_t*>(soPath), len) < 0) {
        out << "WriteRemoteMem failed: " << strerror(errno) << "\n";
    } else {
        regs.sp = sp;
        io.iov_base = &regs;
        io.iov_len = sizeof(regs);
        ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);

        io.iov_base = &origRegs;
        io.iov_len = sizeof(origRegs);
        ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);
        out << "Stack write & register restore OK.\n";
    }

    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
    out << "Detach OK.\n";
    return out.str();
}

extern "C" int InjectorEntry(int argc, char** argv) {
    if (argc < 3) return 1;
    std::ostringstream out;
    RunInjectorCore(argv[1], argv[2], out);
    printf("%s", out.str().c_str());
    return 0;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_app_memreader_MainActivity_runInjector(
        JNIEnv* env, jobject, jstring jPkg, jstring jSoPath) {
    const char* pkg = env->GetStringUTFChars(jPkg, nullptr);
    const char* soPath = env->GetStringUTFChars(jSoPath, nullptr);
    std::ostringstream out;
    std::string res = RunInjectorCore(pkg, soPath, out);
    env->ReleaseStringUTFChars(jPkg, pkg);
    env->ReleaseStringUTFChars(jSoPath, soPath);
    return env->NewStringUTF(res.c_str());
}
