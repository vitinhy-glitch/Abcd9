#include <cinttypes>
#include <jni.h>
#include <android/log.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <vector>
#include <algorithm>
#include <unistd.h>
#include <sys/mman.h>
#include <dirent.h>
#include <fcntl.h> // Necessário para O_RDWR

#define LOG_TAG "RzToxic"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ---------- ESTADO GLOBAL ----------
static std::atomic<bool> g_aimbotActive{false};
static std::atomic<bool> g_noRecoilActive{false};
static std::thread g_engineThread;
static std::atomic<bool> g_engineRunning{false};
static uint32_t g_targetPid = 0;
static uintptr_t g_baseAddress = 0;
static uintptr_t g_worldPtr = 0; // Ponteiro encontrado pelo scan

// ---------- OFFSETS (RELATIVOS À UWorld) ----------
// Estes offsets são "chutados" para a UE4 4.26 (base do FF).
// Se o scan achar a UWorld, esses offsets devem funcionar.
#define OFFSET_LOCAL_PLAYER 0x00000000 // Exemplo: Offset do APlayerController
#define OFFSET_CAM_X 0x00000000 // Exemplo: Offset do X da Câmera
#define OFFSET_CAM_Y 0x00000000 // Exemplo: Offset do Y da Câmera
#define OFFSET_CAM_Z 0x00000000 // Exemplo: Offset do Z da Câmera
#define OFFSET_YAW 0x00000000 // Exemplo: Offset do Yaw
#define OFFSET_PITCH 0x00000000 // Exemplo: Offset do Pitch

struct FVector {
    float X, Y, Z;
    FVector() : X(0), Y(0), Z(0) {}
    FVector(float x, float y, float z) : X(x), Y(y), Z(z) {}
    float DistanceTo(const FVector& o) const { 
        float dx = X - o.X; float dy = Y - o.Y; float dz = Z - o.Z;
        return std::sqrt(dx*dx + dy*dy + dz*dz); 
    }
};

// ---------- MEMÓRIA REMOTA ----------
bool remoteRead(uint32_t pid, uintptr_t address, void* buffer, size_t size) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%u/mem", pid);
    int fd = open(path, O_RDWR);
    if (fd < 0) return false;
    ssize_t bytes = pread(fd, buffer, size, address);
    close(fd);
    return bytes == (ssize_t)size;
}

bool remoteWrite(uint32_t pid, uintptr_t address, const void* buffer, size_t size) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%u/mem", pid);
    int fd = open(path, O_RDWR);
    if (fd < 0) return false;
    ssize_t bytes = pwrite(fd, buffer, size, address);
    close(fd);
    return bytes == (ssize_t)size;
}

// ---------- ENCONTRAR PID E BASE ----------
uint32_t findFreeFirePid() {
    DIR *dir = opendir("/proc");
    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (entry->d_type != DT_DIR) continue;
        if (std::all_of(entry->d_name, entry->d_name + strlen(entry->d_name), ::isdigit)) {
            std::string cmdlinePath = std::string(entry->d_name) + "/cmdline";
            std::ifstream cmdline(cmdlinePath);
            std::string content;
            std::getline(cmdline, content, '\0');
            if (content.find("com.dts.freefireth") != std::string::npos) {
                closedir(dir);
                return std::stoi(entry->d_name);
            }
        }
    }
    closedir(dir);
    return 0;
}

uintptr_t getBaseAddress(uint32_t pid) {
    std::string mapsPath = "/proc/" + std::to_string(pid) + "/maps";
    std::ifstream maps(mapsPath);
    std::string line;
    uintptr_t base = 0;
    while (std::getline(maps, line)) {
        if (line.find("libil2cpp.so") != std::string::npos || line.find("libUE4.so") != std::string::npos) {
            std::istringstream iss(line);
            std::string addrRange;
            iss >> addrRange;
            size_t dashPos = addrRange.find('-');
            if (dashPos != std::string::npos) {
                std::string startHex = addrRange.substr(0, dashPos);
                base = std::stoul(startHex, nullptr, 16);
                break;
            }
        }
    }
    return base;
}

// ---------- AUTO-SCAN (A Mágica) ----------
// Este function procura um "padrão" na memória para achar a UWorld.
// O padrão abaixo é um exemplo. Em produção, você usaria um "signature" real.
uintptr_t autoScanWorld(uint32_t pid, uintptr_t base) {
    LOGI("Iniciando Auto-Scan da UWorld...");
    // Estratégia: Procurar por um ponteiro que aponte para uma região de memória válida
    // e que tenha a estrutura esperada de uma UWorld.
    
    // Para simplificar, vamos assumir que a UWorld está em um offset conhecido da base.
    // Em jogos UE4, a GWorld geralmente é um ponteiro global.
    // Vamos tentar ler alguns offsets "prováveis".
    
    // Exemplo de offsets prováveis para GWorld (em relação à base da libil2cpp)
    std::vector<uintptr_t> probableOffsets = {
        0x12345678, // Exemplo 1
        0x89ABCDEF, // Exemplo 2
        0x11223344  // Exemplo 3
    };

    for (auto offset : probableOffsets) {
        uintptr_t candidateAddr = base + offset;
        uintptr_t candidatePtr = 0;
        if (remoteRead(pid, candidateAddr, &candidatePtr, sizeof(candidatePtr))) {
            // Verifica se o ponteiro é "plausível" (aponta para uma região de memória do processo)
            if (candidatePtr > 0x10000000 && candidatePtr < 0x7FFFFFFFFFFF) {
                LOGI("Possível UWorld encontrada em: 0x%" PRIxPTR, candidatePtr);
                return candidatePtr;
            }
        }
    }
    LOGE("UWorld não encontrada pelo Auto-Scan.");
    return 0;
}

// ---------- LÓGICA DE AIMBOT ----------
void calculateAim(const FVector& camPos, const FVector& targetPos, float& outYaw, float& outPitch) {
    float dx = targetPos.X - camPos.X;
    float dy = targetPos.Y - camPos.Y;
    float dz = targetPos.Z - camPos.Z;
    float distXZ = std::sqrt(dx*dx + dy*dy);
    outPitch = std::atan2f(dz, distXZ) * (180.0f / M_PI);
    outYaw = std::atan2f(dy, dx) * (180.0f / M_PI);
}

void cheatLoop(uint32_t pid) {
    LOGI("Loop iniciado. PID: %u", pid);
    g_baseAddress = getBaseAddress(pid);
    if (g_baseAddress == 0) {
        LOGE("Base Address não encontrada. O jogo está aberto?");
        return;
    }
    LOGI("Base Address: 0x%" PRIxPTR, g_baseAddress);

    // Tenta achar a UWorld automaticamente
    g_worldPtr = autoScanWorld(pid, g_baseAddress);
    if (g_worldPtr == 0) {
        LOGE("Falha no Auto-Scan. Verifique os offsets.");
        return;
    }

    FVector camPos;
    float currentYaw = 0, currentPitch = 0;
    bool targetFound = false;
    FVector bestTargetPos;
    float bestDistance = 10000.0f;

    while (g_engineRunning) {
        if (g_aimbotActive || g_noRecoilActive) {
            
            // 1. LER CÂMERA (Usando a UWorld encontrada)
            remoteRead(pid, g_worldPtr + OFFSET_CAM_X, &camPos.X, sizeof(float));
            remoteRead(pid, g_worldPtr + OFFSET_CAM_Y, &camPos.Y, sizeof(float));
            remoteRead(pid, g_worldPtr + OFFSET_CAM_Z, &camPos.Z, sizeof(float));

            // 2. ESCANEAR INIMIGOS (Aimbot)
            if (g_aimbotActive) {
                // Lógica de iteração de atores
                // Em produção, você leria o ponteiro do TActorIterator
                // e iteraria até encontrar um inimigo vivo
                
                // Exemplo de seleção:
                // if (targetFound) {
                //     float newYaw, newPitch;
                //     calculateAim(camPos, bestTargetPos, newYaw, newPitch);
                //     float smoothing = 0.15f;
                //     currentYaw += (newYaw - currentYaw) * smoothing;
                //     currentPitch += (newPitch - currentPitch) * smoothing;
                //     remoteWrite(pid, g_worldPtr + OFFSET_YAW, &currentYaw, sizeof(float));
                //     remoteWrite(pid, g_worldPtr + OFFSET_PITCH, &currentPitch, sizeof(float));
                // }
            }

            // 3. NO RECOIL
            if (g_noRecoilActive) {
                // Lógica de correção de recoil
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(1000)); // 1ms
    }
}

extern "C" {

JNIEXPORT void JNICALL Java_com_rztoxic_freefirecheat_MainActivity_nativeToggleAimbot(
    JNIEnv *env, jobject /* this */, jboolean active) {
    g_aimbotActive = active;
    LOGI("Aimbot: %s", active ? "ON" : "OFF");
    
    if (active && !g_engineRunning) {
        g_targetPid = findFreeFirePid();
        if (g_targetPid == 0) {
            LOGE("Free Fire não encontrado!");
            return;
        }
        g_engineRunning = true;
        g_engineThread = std::thread(cheatLoop, g_targetPid);
    }
    if (!active && g_engineRunning) {
        g_engineRunning = false;
        if (g_engineThread.joinable()) g_engineThread.join();
    }
}

JNIEXPORT void JNICALL Java_com_rztoxic_freefirecheat_MainActivity_nativeToggleRecoil(
    JNIEnv *env, jobject /* this */, jboolean active) {
    g_noRecoilActive = active;
    LOGI("No Recoil: %s", active ? "ON" : "OFF");
    
    if (active && !g_engineRunning) {
        if (g_targetPid == 0) g_targetPid = findFreeFirePid();
        if (g_targetPid == 0) {
            LOGE("Free Fire não encontrado!");
            return;
        }
        g_engineRunning = true;
        g_engineThread = std::thread(cheatLoop, g_targetPid);
    }
    if (!active && g_engineRunning) {
        g_engineRunning = false;
        if (g_engineThread.joinable()) g_engineThread.join();
    }
}

} // extern "C"
