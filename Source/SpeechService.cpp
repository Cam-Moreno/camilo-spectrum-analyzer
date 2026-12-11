#include "SpeechService.h"
#include "Utf8.h"
#include <chrono>
#include <condition_variable>
#include <mutex>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <array>
#endif

juce::String SpeechBackend::describe(Result result)
{
    switch (result)
    {
        case Result::ok:             return "NVDA: lectura enviada."_u;
        case Result::libraryMissing: return "No se encuentra nvdaControllerClient.dll junto al plugin. Las lecturas solo aparecen en el cuadro de resultados."_u;
        case Result::notRunning:     return "NVDA no está abierto. Las lecturas solo aparecen en el cuadro de resultados."_u;
        case Result::failed:         return "NVDA no aceptó la lectura. Las lecturas solo aparecen en el cuadro de resultados."_u;
        case Result::notSupported:   return "La lectura directa por NVDA solo está disponible en Windows. Las lecturas aparecen en el cuadro de resultados."_u;
    }
    return {};
}

//==============================================================================
#if JUCE_WINDOWS
namespace
{
void speechModuleAnchor() {}

class NvdaBackend final : public SpeechBackend
{
public:
    // The library handle is intentionally never released. This object is owned
    // by an editor, but the DLL it loads must outlive any possible unload of
    // the plugin (FreeLibrary under the loader lock is not allowed). Windows
    // unloads the small NVDA client DLL when the host process exits.
    Result speak(const juce::String& message) override
    {
        if (!load())
            return Result::libraryMissing;

        if (testIfRunning() != 0)
            return Result::notRunning;

        // Interrupt whatever NVDA is still saying so readings never pile up.
        if (cancelSpeech != nullptr)
            cancelSpeech();

        return speakText(message.toWideCharPointer()) == 0 ? Result::ok : Result::failed;
    }

    void cancel() override
    {
        if (load() && cancelSpeech != nullptr && testIfRunning() == 0)
            cancelSpeech();
    }

private:
    using TestIfRunningFunction = long (__cdecl*)();
    using CancelSpeechFunction = long (__cdecl*)();
    using SpeakTextFunction = long (__cdecl*)(const wchar_t*);

    bool load()
    {
        if (library != nullptr)
            return true;

        HMODULE pluginModule = nullptr;
        const auto address = reinterpret_cast<LPCWSTR>(&speechModuleAnchor);
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                address, &pluginModule))
            return false;

        std::array<wchar_t, 32768> modulePath {};
        const auto length = GetModuleFileNameW(pluginModule, modulePath.data(),
                                               static_cast<DWORD>(modulePath.size()));
        if (length == 0 || length >= modulePath.size())
            return false;

        const juce::File pluginBinary(juce::String(modulePath.data()));
        const auto dllFile = pluginBinary.getSiblingFile("nvdaControllerClient.dll");
        const auto handle = LoadLibraryW(dllFile.getFullPathName().toWideCharPointer());
        if (handle == nullptr)
            return false;

        const auto test = reinterpret_cast<TestIfRunningFunction>(
            GetProcAddress(handle, "nvdaController_testIfRunning"));
        const auto speak = reinterpret_cast<SpeakTextFunction>(
            GetProcAddress(handle, "nvdaController_speakText"));
        if (test == nullptr || speak == nullptr)
        {
            FreeLibrary(handle);
            return false;
        }

        testIfRunning = test;
        speakText = speak;
        cancelSpeech = reinterpret_cast<CancelSpeechFunction>(
            GetProcAddress(handle, "nvdaController_cancelSpeech"));
        library = handle;
        return true;
    }

    HMODULE library = nullptr;
    TestIfRunningFunction testIfRunning = nullptr;
    CancelSpeechFunction cancelSpeech = nullptr;
    SpeakTextFunction speakText = nullptr;
};
}

std::unique_ptr<SpeechBackend> createPlatformSpeechBackend()
{
    return std::make_unique<NvdaBackend>();
}
#else
namespace
{
class UnsupportedBackend final : public SpeechBackend
{
public:
    Result speak(const juce::String&) override { return Result::notSupported; }
};
}

std::unique_ptr<SpeechBackend> createPlatformSpeechBackend()
{
    return std::make_unique<UnsupportedBackend>();
}
#endif

//==============================================================================
struct SpeechService::State
{
    std::unique_ptr<SpeechBackend> backend;
    ResultCallback onResult;
    std::shared_ptr<std::atomic<bool>> alive { std::make_shared<std::atomic<bool>>(true) };

    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable exited;
    juce::String pending;
    bool hasPending = false;
    bool cancelRequested = false;
    bool stopRequested = false;
    bool finished = false;
};

namespace
{
void runWorker(const std::shared_ptr<SpeechService::State>& state);
}

SpeechService::SpeechService(std::unique_ptr<SpeechBackend> backendToUse, ResultCallback resultCallback)
    : state(std::make_shared<State>())
{
    state->backend = std::move(backendToUse);
    state->onResult = std::move(resultCallback);
    worker = std::thread([shared = state] { runWorker(shared); });
}

SpeechService::~SpeechService()
{
    // From here on no callback reaches the (possibly destroyed) owner.
    state->alive->store(false);

    std::unique_lock<std::mutex> lock(state->mutex);
    state->stopRequested = true;
    state->wake.notify_one();

    if (state->exited.wait_for(lock, std::chrono::milliseconds(1500), [this] { return state->finished; }))
    {
        lock.unlock();
        worker.join();
    }
    else
    {
        lock.unlock();
        worker.detach();
    }
}

void SpeechService::cancel()
{
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->pending = {};
        state->hasPending = false;
        state->cancelRequested = true;
    }
    state->wake.notify_one();
}

void SpeechService::say(const juce::String& message)
{
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->pending = message;
        state->hasPending = true;
    }
    state->wake.notify_one();
}

namespace
{
void runWorker(const std::shared_ptr<SpeechService::State>& state)
{
    for (;;)
    {
        juce::String message;
        {
            std::unique_lock<std::mutex> lock(state->mutex);
            state->wake.wait(lock, [&] { return state->hasPending || state->cancelRequested || state->stopRequested; });
            if (state->stopRequested)
                break;

            if (state->cancelRequested)
            {
                state->cancelRequested = false;
                lock.unlock();
                state->backend->cancel();
                continue;
            }

            message = state->pending;
            state->pending = {};
            state->hasPending = false;
        }

        if (message.isEmpty())
            continue;

        const auto result = state->backend->speak(message);

        auto flag = state->alive;
        auto callback = state->onResult;
        juce::MessageManager::callAsync([flag, callback, result]
        {
            if (flag->load() && callback)
                callback(result);
        });
    }

    std::lock_guard<std::mutex> lock(state->mutex);
    state->finished = true;
    state->exited.notify_all();
}
}
