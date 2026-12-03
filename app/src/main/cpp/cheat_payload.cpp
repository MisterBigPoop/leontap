#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <dlfcn.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <vector>
#include <array>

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

    // RVA Transform.get_position(Transform _this, out Vector3 value) в libil2cpp.so
    // Подставь актуальное смещение из дампа при необходимости
    constexpr uintptr_t Transform_GetPosition_Injected = 0x0;

    // Смещения указателей на кости/трансформы внутри BipedMap (пример для arm64)
    constexpr uintptr_t Bone_Head = 0x18;
    constexpr uintptr_t Bone_Neck = 0x20;
    constexpr uintptr_t Bone_Spine = 0x28;
    constexpr uintptr_t Bone_Hips = 0x30;
    constexpr uintptr_t Bone_LeftShoulder = 0x38;
    constexpr uintptr_t Bone_LeftElbow = 0x40;
    constexpr uintptr_t Bone_LeftHand = 0x48;
    constexpr uintptr_t Bone_RightShoulder = 0x50;
    constexpr uintptr_t Bone_RightElbow = 0x58;
    constexpr uintptr_t Bone_RightHand = 0x60;
    constexpr uintptr_t Bone_LeftHip = 0x68;
    constexpr uintptr_t Bone_LeftKnee = 0x70;
    constexpr uintptr_t Bone_LeftFoot = 0x78;
    constexpr uintptr_t Bone_RightHip = 0x80;
    constexpr uintptr_t Bone_RightKnee = 0x88;
    constexpr uintptr_t Bone_RightFoot = 0x90;
}

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct Vec2 {
    float x = 0.f, y = 0.f;
};

enum BoneId : int {
    BONE_HEAD = 0,
    BONE_NECK,
    BONE_SPINE,
    BONE_HIPS,
    BONE_L_SHOULDER,
    BONE_L_ELBOW,
    BONE_L_HAND,
    BONE_R_SHOULDER,
    BONE_R_ELBOW,
    BONE_R_HAND,
    BONE_L_HIP,
    BONE_L_KNEE,
    BONE_L_FOOT,
    BONE_R_HIP,
    BONE_R_KNEE,
    BONE_R_FOOT,
    BONE_COUNT
};

struct PlayerSnapshot {
    uintptr_t ptr = 0;
    bool isLocal = false;
    uint8_t team = 0;
    float hp = 0.f;
    float maxHp = 0.f;
    float pitch = 0.f;
    float yaw = 0.f;
    bool hasWorldPos = false;
    Vec3 rootPos{};
    std::array<Vec3, BONE_COUNT> bones{};
};

struct CheatState {
    bool showMenu = true;
    bool espBoxes = true;
    bool espSkeleton = true;
    bool espLines = false;
    bool showTeam = true;
    bool showAim = false;

    int playerCount = 0;
    uintptr_t il2cppBase = 0;
    uintptr_t pmAddr = 0;
    float viewMatrix[16]{};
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

using GetPosInjectedFn = void (*)(uintptr_t transformPtr, Vec3* outPos);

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

static bool ReadTransformPos(uintptr_t transformPtr, Vec3& outPos) {
    if (!transformPtr || !g_State.il2cppBase || Offsets::Transform_GetPosition_Injected == 0) {
        return false;
    }
    auto fn = reinterpret_cast<GetPosInjectedFn>(g_State.il2cppBase + Offsets::Transform_GetPosition_Injected);
    Vec3 tmp{};
    fn(transformPtr, &tmp);
    if (std::isfinite(tmp.x) && std::isfinite(tmp.y) && std::isfinite(tmp.z)) {
        outPos = tmp;
        return true;
    }
    return false;
}

static void FillFallbackSkeleton(const Vec3& root, std::array<Vec3, BONE_COUNT>& bones) {
    bones[BONE_HIPS]       = {root.x, root.y + 0.90f, root.z};
    bones[BONE_SPINE]      = {root.x, root.y + 1.15f, root.z};
    bones[BONE_NECK]       = {root.x, root.y + 1.42f, root.z};
    bones[BONE_HEAD]       = {root.x, root.y + 1.62f, root.z};

    bones[BONE_L_SHOULDER] = {root.x - 0.25f, root.y + 1.38f, root.z};
    bones[BONE_L_ELBOW]    = {root.x - 0.35f, root.y + 1.12f, root.z};
    bones[BONE_L_HAND]     = {root.x - 0.40f, root.y + 0.88f, root.z};

    bones[BONE_R_SHOULDER] = {root.x + 0.25f, root.y + 1.38f, root.z};
    bones[BONE_R_ELBOW]    = {root.x + 0.35f, root.y + 1.12f, root.z};
    bones[BONE_R_HAND]     = {root.x + 0.40f, root.y + 0.88f, root.z};

    bones[BONE_L_HIP]      = {root.x - 0.12f, root.y + 0.88f, root.z};
    bones[BONE_L_KNEE]     = {root.x - 0.14f, root.y + 0.45f, root.z};
    bones[BONE_L_FOOT]     = {root.x - 0.14f, root.y + 0.02f, root.z};

    bones[BONE_R_HIP]      = {root.x + 0.12f, root.y + 0.88f, root.z};
    bones[BONE_R_KNEE]     = {root.x + 0.14f, root.y + 0.45f, root.z};
    bones[BONE_R_FOOT]     = {root.x + 0.14f, root.y + 0.02f, root.z};
}

static void ReadPlayerBones(uintptr_t bipedMap, const Vec3& root, std::array<Vec3, BONE_COUNT>& bones) {
    FillFallbackSkeleton(root, bones);
    if (!bipedMap || Offsets::Transform_GetPosition_Injected == 0) return;

    struct BoneMapEntry {
        BoneId id;
        uintptr_t offset;
    };
    static const BoneMapEntry entries[] = {
        {BONE_HEAD,       Offsets::Bone_Head},
        {BONE_NECK,       Offsets::Bone_Neck},
        {BONE_SPINE,      Offsets::Bone_Spine},
        {BONE_HIPS,       Offsets::Bone_Hips},
        {BONE_L_SHOULDER, Offsets::Bone_LeftShoulder},
        {BONE_L_ELBOW,    Offsets::Bone_LeftElbow},
        {BONE_L_HAND,     Offsets::Bone_LeftHand},
        {BONE_R_SHOULDER, Offsets::Bone_RightShoulder},
        {BONE_R_ELBOW,    Offsets::Bone_RightElbow},
        {BONE_R_HAND,     Offsets::Bone_RightHand},
        {BONE_L_HIP,      Offsets::Bone_LeftHip},
        {BONE_L_KNEE,     Offsets::Bone_LeftKnee},
        {BONE_L_FOOT,     Offsets::Bone_LeftFoot},
        {BONE_R_HIP,      Offsets::Bone_RightHip},
        {BONE_R_KNEE,     Offsets::Bone_RightKnee},
        {BONE_R_FOOT,     Offsets::Bone_RightFoot},
    };

    for (const auto& e : entries) {
        uintptr_t boneTr = 0;
        Vec3 pos{};
        if (SafeRead<uintptr_t>(bipedMap + e.offset, boneTr) && ReadTransformPos(boneTr, pos)) {
            bones[e.id] = pos;
        }
    }
}

static bool WorldToScreen(const Vec3& world, const float* m, int w, int h, Vec2& outScreen) {
    float clipX = world.x * m[0] + world.y * m[4] + world.z * m[8]  + m[12];
    float clipY = world.x * m[1] + world.y * m[5] + world.z * m[9]  + m[13];
    float clipW = world.x * m[3] + world.y * m[7] + world.z * m[11] + m[15];

    if (clipW < 0.01f) return false;

    float ndcX = clipX / clipW;
    float ndcY = clipY / clipW;

    outScreen.x = (ndcX + 1.0f) * 0.5f * static_cast<float>(w);
    outScreen.y = (1.0f - ndcY) * 0.5f * static_cast<float>(h);
    return (outScreen.x >= -200.f && outScreen.x <= w + 200.f &&
            outScreen.y >= -200.f && outScreen.y <= h + 200.f);
}

static void DrawEspOverlay(const CheatState& snap, int w, int h) {
    if (w <= 0 || h <= 0) return;
    ImDrawList* draw = ImGui::GetBackgroundDrawList();

    for (const auto& p : snap.players) {
        if (p.isLocal || !p.hasWorldPos) continue;

        Vec2 foot2D{}, head2D{};
        Vec3 headWorld = p.bones[BONE_HEAD];
        headWorld.y += 0.18f;

        if (!WorldToScreen(p.rootPos, snap.viewMatrix, w, h, foot2D)) continue;
        if (!WorldToScreen(headWorld, snap.viewMatrix, w, h, head2D)) continue;

        ImU32 col = (p.team == 1) ? IM_COL32(255, 70, 70, 255) : IM_COL32(70, 180, 255, 255);

        if (snap.espBoxes) {
            float boxH = std::fabs(foot2D.y - head2D.y);
            float boxW = boxH * 0.5f;
            float left = head2D.x - boxW * 0.5f;
            float top = head2D.y;
            float right = left + boxW;
            float bottom = top + boxH;

            draw->AddRect(ImVec2(left, top), ImVec2(right, bottom), col, 0.f, 0, 2.0f);

            if (p.maxHp > 0.f) {
                float ratio = p.hp / p.maxHp;
                if (ratio < 0.f) ratio = 0.f;
                if (ratio > 1.f) ratio = 1.f;
                float barH = (bottom - top) * ratio;
                draw->AddRectFilled(ImVec2(left - 6.f, bottom - barH), ImVec2(left - 2.f, bottom),
                                    IM_COL32(60, 230, 90, 255));
            }

            char label[64];
            snprintf(label, sizeof(label), "HP %.0f", p.hp);
            draw->AddText(ImVec2(left, top - 18.f), IM_COL32(255, 255, 255, 255), label);
        }

        if (snap.espSkeleton) {
            static const int pairs[][2] = {
                {BONE_HEAD, BONE_NECK},
                {BONE_NECK, BONE_SPINE},
                {BONE_SPINE, BONE_HIPS},
                {BONE_NECK, BONE_L_SHOULDER},
                {BONE_L_SHOULDER, BONE_L_ELBOW},
                {BONE_L_ELBOW, BONE_L_HAND},
                {BONE_NECK, BONE_R_SHOULDER},
                {BONE_R_SHOULDER, BONE_R_ELBOW},
                {BONE_R_ELBOW, BONE_R_HAND},
                {BONE_HIPS, BONE_L_HIP},
                {BONE_L_HIP, BONE_L_KNEE},
                {BONE_L_KNEE, BONE_L_FOOT},
                {BONE_HIPS, BONE_R_HIP},
                {BONE_R_HIP, BONE_R_KNEE},
                {BONE_R_KNEE, BONE_R_FOOT},
            };

            for (const auto& pair : pairs) {
                Vec2 a{}, b{};
                if (WorldToScreen(p.bones[pair[0]], snap.viewMatrix, w, h, a) &&
                    WorldToScreen(p.bones[pair[1]], snap.viewMatrix, w, h, b)) {
                    draw->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), col, 1.8f);
                }
            }
        }

        if (snap.espLines) {
            draw->AddLine(ImVec2(w * 0.5f, static_cast<float>(h)), ImVec2(foot2D.x, foot2D.y), col, 1.4f);
        }
    }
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
        float vm[16]{};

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
                    uintptr_t stats = 0, aim = 0, tr = 0, biped = 0, pmc = 0;
                    float hp = 0.f, maxHp = 0.f, pitch = 0.f, yaw = 0.f;

                    SafeRead<uint8_t>(pc + Offsets::PC_IsLocal, isLocal);
                    SafeRead<uint8_t>(pc + Offsets::PC_Team, team);
                    SafeRead<uintptr_t>(pc + Offsets::PC_Transform, tr);
                    SafeRead<uintptr_t>(pc + Offsets::PC_BipedMap, biped);

                    if (SafeRead<uintptr_t>(pc + Offsets::PC_PlayerStats, stats) && stats) {
                        SafeRead<float>(stats + Offsets::Stats_CurrentHP, hp);
                        SafeRead<float>(stats + Offsets::Stats_MaxHP, maxHp);
                    }
                    if (SafeRead<uintptr_t>(pc + Offsets::PC_AimController, aim) && aim) {
                        SafeRead<float>(aim + Offsets::Aim_Pitch, pitch);
                        SafeRead<float>(aim + Offsets::Aim_Yaw, yaw);
                    }

                    if (isLocal && SafeRead<uintptr_t>(pc + Offsets::PC_PlayerMainCamera, pmc) && pmc) {
                        for (int k = 0; k < 16; k++) {
                            SafeRead<float>(pmc + Offsets::PMC_ViewMatrix + k * 4, vm[k]);
                        }
                    }

                    PlayerSnapshot snap{};
                    snap.ptr = pc;
                    snap.isLocal = (isLocal != 0);
                    snap.team = team;
                    snap.hp = hp;
                    snap.maxHp = maxHp;
                    snap.pitch = pitch;
                    snap.yaw = yaw;

                    Vec3 root{};
                    if (ReadTransformPos(tr, root)) {
                        snap.hasWorldPos = true;
                        snap.rootPos = root;
                        ReadPlayerBones(biped, root, snap.bones);
                    }

                    list.push_back(snap);
                }
            }
        }

        pthread_mutex_lock(&g_State.mtx);
        g_State.pmAddr = pm;
        g_State.playerCount = count;
        memcpy(g_State.viewMatrix, vm, sizeof(vm));
        g_State.players.swap(list);
        pthread_mutex_unlock(&g_State.mtx);

        usleep(16000); // ~60 Hz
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

    CheatState localSnap{};
    pthread_mutex_lock(&g_State.mtx);
    localSnap.espBoxes = g_State.espBoxes;
    localSnap.espSkeleton = g_State.espSkeleton;
    localSnap.espLines = g_State.espLines;
    localSnap.showTeam = g_State.showTeam;
    localSnap.showAim = g_State.showAim;
    localSnap.playerCount = g_State.playerCount;
    localSnap.il2cppBase = g_State.il2cppBase;
    localSnap.pmAddr = g_State.pmAddr;
    memcpy(localSnap.viewMatrix, g_State.viewMatrix, sizeof(localSnap.viewMatrix));
    localSnap.players = g_State.players;
    pthread_mutex_unlock(&g_State.mtx);

    DrawEspOverlay(localSnap, g_Width, g_Height);

    if (g_State.showMenu) {
        ImGui::Begin("leontap Internal", &g_State.showMenu);
        ImGui::Checkbox("Box ESP", &g_State.espBoxes);
        ImGui::Checkbox("Skeleton ESP", &g_State.espSkeleton);
        ImGui::Checkbox("Snaplines", &g_State.espLines);
        ImGui::Checkbox("Show Team", &g_State.showTeam);
        ImGui::Checkbox("Show Pitch / Yaw", &g_State.showAim);

        ImGui::Text("il2cpp: 0x%llx", (unsigned long long)localSnap.il2cppBase);
        ImGui::Text("PM: 0x%llx | Slots: %d", (unsigned long long)localSnap.pmAddr, localSnap.playerCount);

        ImGui::Separator();
        for (const auto& p : localSnap.players) {
            ImGui::Text("PC 0x%llx | Loc:%d | HP:%.0f/%.0f",
                        (unsigned long long)p.ptr, p.isLocal ? 1 : 0, p.hp, p.maxHp);
            if (localSnap.showTeam) {
                ImGui::SameLine();
                ImGui::Text("| Team:%u", p.team);
            }
            if (localSnap.showAim) {
                ImGui::Text("  Pitch:%.1f Yaw:%.1f", p.pitch, p.yaw);
            }
        }
        ImGui::End();
    }

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

static void WriteArm64Jump(uint8_t* dst, uintptr_t target) {
    uint32_t ldr = 0x58000050;
    uint32_t br  = 0xD61F0200;
    memcpy(dst, &ldr, 4);
    memcpy(dst + 4, &br, 4);
    memcpy(dst + 8, &target, 8);
}

static EGLBoolean Hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    RenderOverlay();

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
