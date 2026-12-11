#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

// Where the spoken text goes. The Windows implementation talks to NVDA; tests
// use a fake. speak() is only ever called from the service's worker thread, so
// a slow or hung screen reader can never block the host's UI thread.
class SpeechBackend
{
public:
    enum class Result
    {
        ok,
        libraryMissing, // nvdaControllerClient.dll not found next to the plugin
        notRunning,     // NVDA is not running
        failed,         // NVDA did not accept the text
        notSupported    // this platform has no direct speech
    };

    virtual ~SpeechBackend() = default;
    virtual Result speak(const juce::String& message) = 0;
    // Stops whatever is being said right now. Called on the worker thread, like speak().
    virtual void cancel() {}

    static juce::String describe(Result result);
};

std::unique_ptr<SpeechBackend> createPlatformSpeechBackend();

// Sends text to a SpeechBackend on a worker thread. If several messages arrive
// while one is being spoken, only the newest is kept ("latest wins"), so quickly
// repeated shortcuts do not build up a queue of outdated readings.
class SpeechService final
{
public:
    // resultCallback runs on the message thread, never after the service is destroyed.
    using ResultCallback = std::function<void(SpeechBackend::Result)>;

    SpeechService(std::unique_ptr<SpeechBackend> backendToUse, ResultCallback resultCallback);
    // Waits up to 1.5 s for the worker. If the backend is stuck (a hung screen
    // reader), the worker is detached instead of blocking the host's UI thread;
    // it owns everything it touches and ends by itself when the backend returns.
    ~SpeechService();

    void say(const juce::String& message);
    // Drops anything waiting to be said and stops the voice that is speaking.
    void cancel();

    struct State; // internal; public only so the worker function can name it

private:
    std::shared_ptr<State> state;
    std::thread worker;

    JUCE_DECLARE_NON_COPYABLE(SpeechService)
};
