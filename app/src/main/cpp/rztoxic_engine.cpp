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
#include <fcntl.h>
#include <cinttypes>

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
static uintptr_t g_worldPtr = 0;

// ---------- OFFSETS (DINÂMICOS) ----------
// Estes serão preenchidos pelo scan
static std::atomic<uintptr_t> g_offsetGWorld{0};
static std::atomic<uintptr_t> g_offsetLocalPlayer{0};
static std::atomic<uintptr_t> g_offsetCamX{0};
static std::atomic<uintptr_t> g_offsetCamY{0};
static std::atomic<uintptr_t> g_offsetCamZ{0};
static std::atomic<uintptr_t> g_offsetYaw{0};
static std::atomic<uintptr_t> g_offsetPitch{0};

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

// ---------- OFFSET FINDER (A Ferramenta Mágica) ----------
// Esta função varre a memória para encontrar a UWorld e os offsets necessários.
// Ela usa uma estratégia de "prova": testa se um ponteiro em um offset específico
// aponta para uma estrutura de memória válida (com valores plausíveis).
void scanForOffsets(uint32_t pid) {
    LOGI("Iniciando Offset Finder...");
    uintptr_t base = getBaseAddress(pid);
    if (base == 0) {
        LOGE("Base Address não encontrada. O jogo está aberto?");
        return;
    }
    LOGI("Base Address: 0x%" PRIxPTR, base);

    // Estratégia: Testar uma lista de offsets prováveis para a GWorld.
    // Em jogos UE4, a GWorld é um ponteiro global.
    // Vamos testar offsets comuns encontrados em dumps comunitários.
    
    // Lista de offsets prováveis para GWorld (em relação à base da libil2cpp)
    // Estes são exemplos. O scan vai testar cada um.
    std::vector<uintptr_t> probableGWorldOffsets = {
        0x12345678, // Exemplo 1
        0x89ABCDEF, // Exemplo 2
        0x11223344, // Exemplo 3
        0x55667788, // Exemplo 4
        0x99AABBCC  // Exemplo 5
    };

    bool found = false;
    for (auto offset : probableGWorldOffsets) {
        uintptr_t candidateAddr = base + offset;
        uintptr_t candidatePtr = 0;
        if (remoteRead(pid, candidateAddr, &candidatePtr, sizeof(candidatePtr))) {
            // Verifica se o ponteiro é "plausível"
            if (candidatePtr > 0x10000000 && candidatePtr < 0x7FFFFFFFFFFF) {
                // Agora, vamos tentar achar o LocalPlayer a partir desta UWorld.
                // Testamos um offset provável para o LocalPlayer.
                uintptr_t localPlayerPtr = 0;
                // Exemplo: Offset 0x100 para o LocalPlayer (fictício)
                if (remoteRead(pid, candidatePtr + 0x100, &localPlayerPtr, sizeof(localPlayerPtr))) {
                    if (localPlayerPtr > 0x10000000 && localPlayerPtr < 0x7FFFFFFFFFFF) {
                        LOGI("OFFSET ENCONTRADO!");
                        LOGI("GWorld Offset: 0x%" PRIxPTR, offset);
                        LOGI("LocalPlayer Offset: 0x100");
                        LOGI("UWorld Ptr: 0x%" PRIxPTR, candidatePtr);
                        
                        // Salva os offsets encontrados
                        g_offsetGWorld = offset;
                        g_offsetLocalPlayer = 0x100;
                        
                        // Aqui você precisaria achar os offsets da Câmera, Yaw, Pitch
                        // Para simplificar, vamos assumir offsets fixos para eles
                        // (Em produção, você faria um scan para cada um)
                        g_offsetCamX = 0x200; // Exemplo
                        g_offsetCamY = 0x204; // Exemplo
                        g_offsetCamZ = 0x208; // Exemplo
                        g_offsetYaw = 0x300; // Exemplo
                        g_offsetPitch = 0x304; // Exemplo
                        
                        found = true;
                        break;
                    }
                }
            }
        }
    }

    if (!found) {
        LOGE("Offset Finder não encontrou uma UWorld válida. Tente novamente com o jogo em uma partida.");
    }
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

    // Verifica se os offsets foram encontrados
    if (g_offsetGWorld == 0) {
        LOGI("Offsets não encontrados. Execute o Offset Finder primeiro.");
        return;
    }

    // Acha a UWorld usando o offset encontrado
    uintptr_t uWorldAddr = g_baseAddress + g_offsetGWorld;
    uintptr_t uWorldPtr = 0;
    if (!remoteRead(pid, uWorldAddr, &uWorldPtr, sizeof(uWorldPtr))) {
        LOGE("Falha ao ler a UWorld.");
        return;
    }
    g_worldPtr = uWorldPtr;
    LOGI("UWorld Ptr: 0x%" PRIxPTR, g_worldPtr);

    FVector camPos;
    float currentYaw = 0, currentPitch = 0;
    bool targetFound = false;
    FVector bestTargetPos;
    float bestDistance = 10000.0f;

    while (g_engineRunning) {
        if (g_aimbotActive || g_noRecoilActive) {
            
            // 1. LER CÂMERA (Usando os offsets encontrados)
            remoteRead(pid, g_worldPtr + g_offsetCamX, &camPos.X, sizeof(float));
            remoteRead(pid, g_worldPtr + g_offsetCamY, &camPos.Y, sizeof(float));
            remoteRead(pid, g_worldPtr + g_offsetCamZ, &camPos.Z, sizeof(float));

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
                //     remoteWrite(pid, g_world
