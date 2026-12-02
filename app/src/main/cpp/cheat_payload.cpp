#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <dlfcn.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"

#define LOG_TAG "InternalCheat"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace Offsets {
    constexpr uintptr_t PlayerManager_TypeInfo = 0x10995B0;
    constexpr uintptr_t Il2CppClass_StaticFields = 0xB8;
    constexpr uintptr_t PM_PlayerHashSet = 0x28;

    constexpr uintptr_t HashSet_Array = 0x10;
    constexpr uintptr_t Array_Count = 0x18;
    constexpr uintptr_t Array_Data = 0x20;

    constexpr uintptr_t PC_CachedPtr = 0x10;
    constexpr uintptr_t PC_BipedMap = 0x30;
    constexpr uintptr_t PC_IsLocal = 0x44;
    constexpr uintptr_t PC_AimController = 0x50;
    constexpr uintptr_t PC_PlayerStats = 0x70;
    constexpr uintptr_t PC_Team = 0x90;
    constexpr uintptr_t PC_PlayerMainCamera = 0xB0;
    constexpr uintptr_t PC_Transform = 0xC8;
    constexpr uintptr_t PC_PhotonPlayer = 0x120;

    constexpr uintptr_t Stats_CurrentHP = 0x10;
    constexpr uintptr_t Stats_MaxHP = 0x14;

    constexpr uintptr_t Aim_SensX = 0x50;
    constexpr uintptr_t Aim_SensY = 0x54;
    constexpr uintptr_t Aim_Pitch = 0xA8;
    constexpr uintptr_t Aim_Yaw = 0xAC;

    constexpr uintptr_t PMC_Camera = 0x18;
    constexpr uintptr_t PMC_ViewMatrix = 0x70;
    constexpr uintptr_t PMC_ProjMatrix = 0xB0;
}

struct PlayerSnapshot {
    uintptr_t ptr;
    bool isLocal;
    uint8_t team;
    float hp;
    float maxHp;
    float pitch;
    float yaw;
};

struct CheatState {
    bool showMenu = true;
    bool espEnabled = true;
    bool showTeam = true;
    bool showAim = false;
    int playerCount = 0;
    uintptr_t il2cppBase = 0;
    uintptr_t pmAddr = 0;
    std::vector<PlayerSnapshot> players;
    pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
};

static CheatState g_State;
static bool g_ImGuiInit = false;
static int g_Width = 0;
static int g_Height = 0;

static EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay dpy, EGLSurface surface) = nullptr;
static uint8_t g_OrigBytes[16];
static void* g_TargetFunc = nullptr;

static uintptr_t FindLibBase(const char* name) {
    FILE* fp = fopen("/proc/self/maps", "r");
    if (!fp) return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, name)) {
            base = strtoull(line, nullptr, 16);
            break;
        }
    }
    fclose(fp);
    return base;
}

template<typename T>
static bool SafeRead(uintptr_t addr, T& out) {
    if (addr < 0x10000 || addr > 0x7FFFFFFFFFFFULL) return false;
    out = *reinterpret_cast<const T*>(addr);
    return true;
}

static void* ReaderLoop(void*) {
    while (!g_State.il2cppBase) {
        g_State.il2cppBase = FindLibBase("libil2cpp.so");
        usleep(500000);
    }
    LOGI("libil2cpp.so base: 0x%llx", (unsigned long long)g_State.il2cppBase);

    while (true) {
        std::vector<PlayerSnapshot> list;
        uintptr_t pm = 0;
        int count = 0;

        uintptr_t typeInfo = 0, staticFields = 0, hashSet = 0, arr = 0;
        if (SafeRead<uintptr_t>(g_State.il2cppBase + Offsets::PlayerManager_TypeInfo, typeInfo) &&
            SafeRead<uintptr_t>(typeInfo + Offsets::Il2CppClass_StaticFields, staticFields) &&
            SafeRead<uintptr_t>(staticFields, pm) &&
            SafeRead<uintptr_t>(pm + Offsets::PM_PlayerHashSet, hashSet) &&
            SafeRead<uintptr_t>(hashSet + Offsets::HashSet_Array, arr) &&
            SafeRead<int32_t>(arr + Offsets::Array_Count, count)) {

            if (count > 0 && count < 128) {
                for (int i = 0; i < count; i++) {
                    uintptr_t pc = 0;
                    if (!SafeRead<uintptr_t>(arr + Offsets::Array_Data + i * 8, pc) || !pc) continue;

                    uint8_t isLocal = 0, team = 0;
                    uintptr_t stats = 0, aim = 0;
                    float hp = 0.f, maxHp = 0.f, pitch = 0.f, yaw = 0.f;

                    SafeRead<uint8_t>(pc + Offsets::PC_IsLocal, isLocal);
                    SafeRead<uint8_t>(pc + Offsets::PC_Team, team);
                    if (SafeRead<uintptr_t>(pc + Offsets::PC_PlayerStats, stats) && stats) {
                        SafeRead<float>(stats + Offsets::Stats_CurrentHP, hp);
                        SafeRead<float>(stats + Offsets::Stats_MaxHP, maxHp);
                    }
                    if (SafeRead<uintptr_t>(pc + Offsets::PC_AimController, aim) && aim) {
                        SafeRead<float>(aim + Offsets::Aim_Pitch, pitch);
                        SafeRead<float>(aim + Offsets::Aim_Yaw, yaw);
                    }

                    list.push_back({pc, isLocal != 0, team, hp, maxHp, pitch, yaw});
                }
            }
        }

        pthread_mutex_lock(&g_State.mtx);
        g_State.pmAddr = pm;
        g_State.playerCount = count;
        g_State.players.swap(list);
        pthread_mutex_unlock(&g_State.mtx);

        usleep(50000); // ~20 Hz
    }
    return nullptr;
}

static void RenderOverlay() {
    if (!g_ImGuiInit) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        ImGui::StyleColorsDark();
        ImGui_ImplOpenGL3_Init("#version 300 es");
        g_ImGuiInit = true;
    }

    EGLDisplay dpy = eglGetCurrentDisplay();
    EGLSurface surf = eglGetCurrentSurface(EGL_DRAW);
    eglQuerySurface(dpy, surf, EGL_WIDTH, &g_Width);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &g_Height);

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)g_Width, (float)g_Height);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    ImGui::Begin("Menu Toggle", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
    if (ImGui::Button(g_State.showMenu ? "Hide Menu" : "Show Menu")) {
        g_State.showMenu = !g_State.showMenu;
    }
    ImGui::End();

    if (g_State.showMenu) {
        ImGui::Begin("Internal Cheat", &g_State.showMenu);
        ImGui::Checkbox("ESP / Player List", &g_State.espEnabled);
        ImGui::Checkbox("Show Team", &g_State.showTeam);
        ImGui::Checkbox("Show Pitch / Yaw", &g_State.showAim);

        pthread_mutex_lock(&g_State.mtx);
        ImGui::Text("il2cpp: 0x%llx", (unsigned long long)g_State.il2cppBase);
        ImGui::Text("PM: 0x%llx | Slots: %d", (unsigned long long)g_State.pmAddr, g_State.playerCount);

        if (g_State.espEnabled) {
            ImGui::Separator();
            for (const auto& p : g_State.players) {
                ImGui::Text("PC 0x%llx | Loc:%d | HP:%.0f/%.0f",
                            (unsigned long long)p.ptr, p.isLocal ? 1 : 0, p.hp, p.maxHp);
                if (g_State.showTeam) {
                    ImGui::SameLine();
                    ImGui::Text("| Team:%u", p.team);
                }
                if (g_State.showAim) {
                    ImGui::Text("  Pitch:%.1f Yaw:%.1f", p.pitch, p.yaw);
                }
            }
        }
        pthread_mutex_unlock(&g_State.mtx);

        ImGui::End();
    }

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

// Простой arm64 абсолютный прыжок через x16
static void WriteArm64Jump(uint8_t* dst, uintptr_t target) {
    // LDR X16, #8 ; BR X16 ; .quad target
    uint32_t ldr = 0x58000050; // ldr x16, .+8
    uint32_t br  = 0xD61F0200; // br x16
    memcpy(dst, &ldr, 4);
    memcpy(dst + 4, &br, 4);
    memcpy(dst + 8, &target, 8);
}

static EGLBoolean Hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    RenderOverlay();

    // Временно восстанавливаем оригинальные байты для вызова оригинала
    uintptr_t pageSize = sysconf(_SC_PAGESIZE);
    uintptr_t pageStart = reinterpret_cast<uintptr_t>(g_TargetFunc) & ~(pageSize - 1);
    mprotect(reinterpret_cast<void*>(pageStart), pageSize * 2, PROT_READ | PROT_WRITE | PROT_EXEC);
    memcpy(g_TargetFunc, g_OrigBytes, sizeof(g_OrigBytes));
    __builtin___clear_cache(reinterpret_cast<char*>(g_TargetFunc), reinterpret_cast<char*>(g_TargetFunc) + sizeof(g_OrigBytes));

    EGLBoolean res = orig_eglSwapBuffers(dpy, surface);

    WriteArm64Jump(reinterpret_cast<uint8_t*>(g_TargetFunc), reinterpret_cast<uintptr_t>(&Hook_eglSwapBuffers));
    __builtin___clear_cache(reinterpret_cast<char*>(g_TargetFunc), reinterpret_cast<char*>(g_TargetFunc) + sizeof(g_OrigBytes));
    mprotect(reinterpret_cast<void*>(pageStart), pageSize * 2, PROT_READ | PROT_EXEC);

    return res;
}

static void* HookThread(void*) {
    void* eglHandle = nullptr;
    while (!eglHandle) {
        eglHandle = dlopen("libEGL.so", RTLD_LAZY);
        usleep(200000);
    }

    g_TargetFunc = dlsym(eglHandle, "eglSwapBuffers");
    if (!g_TargetFunc) {
        LOGI("eglSwapBuffers not found");
        return nullptr;
    }

    orig_eglSwapBuffers = reinterpret_cast<EGLBoolean (*)(EGLDisplay, EGLSurface)>(g_TargetFunc);
    memcpy(g_OrigBytes, g_TargetFunc, sizeof(g_OrigBytes));

    uintptr_t pageSize = sysconf(_SC_PAGESIZE);
    uintptr_t pageStart = reinterpret_cast<uintptr_t>(g_TargetFunc) & ~(pageSize - 1);
    mprotect(reinterpret_cast<void*>(pageStart), pageSize * 2, PROT_READ | PROT_WRITE | PROT_EXEC);
    WriteArm64Jump(reinterpret_cast<uint8_t*>(g_TargetFunc), reinterpret_cast<uintptr_t>(&Hook_eglSwapBuffers));
    __builtin___clear_cache(reinterpret_cast<char*>(g_TargetFunc), reinterpret_cast<char*>(g_TargetFunc) + sizeof(g_OrigBytes));
    mprotect(reinterpret_cast<void*>(pageStart), pageSize * 2, PROT_READ | PROT_EXEC);

    LOGI("Hooked eglSwapBuffers at %p", g_TargetFunc);
    return nullptr;
}

__attribute__((constructor))
static void OnLoad() {
    pthread_t t1, t2;
    pthread_create(&t1, nullptr, ReaderLoop, nullptr);
    pthread_create(&t2, nullptr, HookThread, nullptr);
}
