#include <jni.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/uio.h>
#include <sys/mman.h>
#include <elf.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cerrno>
#include <string>
#include <sstream>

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

static uintptr_t GetLocalBase(const char* libName) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, libName)) {
            base = strtoull(line, nullptr, 16);
            break;
        }
    }
    fclose(f);
    return base;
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

static uintptr_t ResolveRemoteDlopen(const char* libName, uintptr_t remoteBase) {
    uintptr_t localBase = GetLocalBase(libName);
    if (!localBase || !remoteBase) return 0;

    void* h = dlopen(libName, RTLD_LAZY);
    if (!h) return 0;

    void* sym = dlsym(h, "dlopen");
    if (!sym) {
        dlclose(h);
        return 0;
    }

    uintptr_t localAddr = reinterpret_cast<uintptr_t>(sym);
    uintptr_t offset = (localAddr > localBase) ? (localAddr - localBase) : 0;
    dlclose(h);
    return (offset > 0) ? (remoteBase + offset) : 0;
}

static std::string RunInjectorCore(int pid, const char* soPath) {
    std::ostringstream out;
    if (pid <= 0) {
        out << "Invalid PID: " << pid << "\n";
        return out.str();
    }

    if (ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) < 0) {
        out << "PTRACE_ATTACH failed: " << strerror(errno) << "\n";
        return out.str();
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        out << "waitpid failed: " << strerror(errno) << "\n";
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return out.str();
    }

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
    uintptr_t dlRemote = GetRemoteBase(pid, "libdl.so");
    uintptr_t remoteDlopen = ResolveRemoteDlopen("libc.so", libcRemote);
    if (!remoteDlopen && dlRemote) {
        remoteDlopen = ResolveRemoteDlopen("libdl.so", dlRemote);
    }

    out << "PID: " << pid
        << " | libc: 0x" << std::hex << libcRemote
        << " | dlopen: 0x" << remoteDlopen << std::dec << "\n";

    if (!remoteDlopen) {
        out << "Failed to resolve remote dlopen.\n";
        io.iov_base = &origRegs;
        io.iov_len = sizeof(origRegs);
        ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return out.str();
    }

    size_t len = strlen(soPath) + 1;
    uintptr_t sp = (regs.sp - ((len + 15) & ~15ULL)) & ~15ULL;
    if (WriteRemoteMem(pid, sp, reinterpret_cast<const uint8_t*>(soPath), len) < 0) {
        out << "WriteRemoteMem failed: " << strerror(errno) << "\n";
    } else {
        regs.sp = sp;
        regs.regs[0] = sp;
        regs.regs[1] = RTLD_NOW;
        regs.regs[30] = 0;
        regs.pc = remoteDlopen;

        io.iov_base = &regs;
        io.iov_len = sizeof(regs);
        if (ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io) == 0 &&
            ptrace(PTRACE_CONT, pid, nullptr, nullptr) == 0) {
            waitpid(pid, &status, 0);
            struct user_pt_regs retRegs{};
            io.iov_base = &retRegs;
            io.iov_len = sizeof(retRegs);
            if (ptrace(PTRACE_GETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io) == 0) {
                out << "dlopen handle: 0x" << std::hex << retRegs.regs[0] << std::dec << "\n";
            }
        } else {
            out << "Remote call failed: " << strerror(errno) << "\n";
        }

        io.iov_base = &origRegs;
        io.iov_len = sizeof(origRegs);
        ptrace(PTRACE_SETREGSET, pid, reinterpret_cast<void*>(NT_PRSTATUS), &io);
    }

    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
    out << "Detach OK.\n";
    return out.str();
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_app_memreader_MainActivity_runInjector(
        JNIEnv* env, jobject, jint pid, jstring jSoPath) {
    const char* soPath = env->GetStringUTFChars(jSoPath, nullptr);
    std::string res = RunInjectorCore(static_cast<int>(pid), soPath);
    env->ReleaseStringUTFChars(jSoPath, soPath);
    return env->NewStringUTF(res.c_str());
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <pid> <so_path>\n", argc > 0 ? argv[0] : "injector_bin");
        return 1;
    }
    int pid = atoi(argv[1]);
    std::string res = RunInjectorCore(pid, argv[2]);
    printf("%s", res.c_str());
    fflush(stdout);
    return 0;
}
