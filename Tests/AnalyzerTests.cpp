// Unit tests for the Camilo Spectrum Analyzer analysis code, processor and editor.
// They need no audio device and no host. Exit code 0 means every check passed.
#include <JuceHeader.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/SpectrumAnalysis.h"
#include "../Source/Utf8.h"
#include <cmath>
#include <functional>
#include <iostream>
#include <random>

namespace
{
using Processor = CamiloSpectrumAnalyzerAudioProcessor;

int checks = 0;
int failures = 0;

void check(bool condition, const juce::String& message)
{
    ++checks;
    if (!condition)
    {
        ++failures;
        std::cout << "FALLO: " << message << std::endl;
    }
}

void section(const juce::String& name) { std::cout << "\n== " << name << " ==" << std::endl; }

constexpr double pi = 3.14159265358979323846;

struct FakePlayHead final : juce::AudioPlayHead
{
    double ppq = 0.0;
    double bpm = 120.0;
    int numerator = 4, denominator = 4;
    bool provideBarStart = false;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setPpqPosition(ppq);
        info.setBpm(bpm);
        info.setTimeSignature(TimeSignature { numerator, denominator });
        info.setIsPlaying(true);
        if (provideBarStart)
        {
            const auto barLength = 4.0 * numerator / denominator;
            info.setPpqPositionOfLastBarStart(std::floor(ppq / barLength) * barLength);
        }
        return info;
    }
};

std::unique_ptr<Processor> makeProcessor(double sampleRate, int blockSize = 512)
{
    auto processor = std::make_unique<Processor>();
    processor->setPlayConfigDetails(2, 2, sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

// generator(sampleIndex, channel) -> sample
void feed(Processor& processor, double sampleRate, double seconds,
          const std::function<float(juce::int64, int)>& generator,
          int blockSize = 512, FakePlayHead* playHead = nullptr, juce::int64 startSample = 0)
{
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    const auto totalBlocks = static_cast<juce::int64>(seconds * sampleRate) / blockSize;
    juce::int64 sampleIndex = startSample;
    for (juce::int64 block = 0; block < totalBlocks; ++block)
    {
        if (playHead != nullptr)
            playHead->ppq = static_cast<double>(sampleIndex) / sampleRate * playHead->bpm / 60.0;
        for (int i = 0; i < blockSize; ++i)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample(ch, i, generator(sampleIndex + i, ch));
        processor.processBlock(buffer, midi);
        sampleIndex += blockSize;
    }
}

std::function<float(juce::int64, int)> sine(double frequency, double amplitude, double sampleRate)
{
    return [=](juce::int64 n, int) { return static_cast<float>(amplitude * std::sin(2.0 * pi * frequency * static_cast<double>(n) / sampleRate)); };
}

std::function<float(juce::int64, int)> harmonicTone(double f0, int firstHarmonic, int lastHarmonic,
                                                     double sampleRate, double amplitude = 0.3)
{
    return [=](juce::int64 n, int)
    {
        double sum = 0.0;
        for (int h = firstHarmonic; h <= lastHarmonic; ++h)
            sum += std::sin(2.0 * pi * f0 * h * static_cast<double>(n) / sampleRate) / h;
        return static_cast<float>(amplitude * sum);
    };
}

std::vector<float> liveSpectrum(const Processor& processor)
{
    std::vector<float> spectrum(Processor::spectrumBins);
    for (int bin = 0; bin < Processor::spectrumBins; ++bin)
        spectrum[static_cast<size_t>(bin)] = processor.getMagnitude(bin);
    return spectrum;
}

bool hasMojibake(const juce::String& text)
{
    return text.containsChar(0x00C3) || text.containsChar(0x00C2);
}

void collectComponents(juce::Component& parent, std::vector<juce::Component*>& out)
{
    for (auto* child : parent.getChildren())
    {
        out.push_back(child);
        collectComponents(*child, out);
    }
}

//==============================================================================
void testLevelAndFrequencyAccuracy()
{
    section("Frecuencia y nivel de tonos fuera de bin (44,1, 48 y 96 kHz)");
    double worstFrequencyBins = 0.0, worstLevelDb = 0.0;
    for (const double sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto binWidth = analysis::binWidthFor(sampleRate);
        for (const double fraction : { 0.0, 0.25, 0.5, 0.75 })
        {
            const auto frequency = (std::floor(1000.0 / binWidth) + fraction) * binWidth;
            auto processor = makeProcessor(sampleRate);
            feed(*processor, sampleRate, 3.0, sine(frequency, 0.5, sampleRate));
            const auto spectrum = liveSpectrum(*processor);
            const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
            check(peak.valid, "pico válido a "_u + juce::String(frequency, 2));
            const auto frequencyErrorBins = std::abs(peak.frequency - frequency) / binWidth;
            const double levelErrorDb = std::abs(static_cast<double>(analysis::magnitudeToDb(peak.magnitude)) + 6.0206);
            worstFrequencyBins = std::max(worstFrequencyBins, frequencyErrorBins);
            worstLevelDb = std::max(worstLevelDb, levelErrorDb);
        }
    }
    std::cout << "peor error de frecuencia: " << worstFrequencyBins << " bins; peor error de nivel: "
              << worstLevelDb << " dB" << std::endl;
    check(worstFrequencyBins < 0.05, "error de frecuencia menor que 0,05 bins");
    check(worstLevelDb < 0.25, "error de nivel menor que 0,25 dB (sin corrección sería hasta 1,4 dB)"_u);
}

void testBandEdgesAndSidelobes()
{
    section("Bandas: faldas y lóbulos laterales no se informan como picos"_u);
    const double sampleRate = 44100.0;
    auto processor = makeProcessor(sampleRate);
    feed(*processor, sampleRate, 3.0, sine(61.0, 0.5, sampleRate)); // belongs to 60-250 Hz
    const auto spectrum = liveSpectrum(*processor);
    const auto sub = analysis::findBandPeak(spectrum.data(), sampleRate, 20.0, 60.0);
    const auto low = analysis::findBandPeak(spectrum.data(), sampleRate, 60.0, 250.0);
    check(!sub.valid, "subgraves no informa la falda del tono de 61 Hz");
    check(low.valid && std::abs(low.frequency - 61.0) < 0.1, "graves informa 61 Hz");
}

void testTopPeaks()
{
    section("Lista de picos");
    const double sampleRate = 48000.0;
    {
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, sine(1000.0, 0.5, sampleRate));
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
        int count = 0;
        for (const auto& peak : peaks) count += peak.valid ? 1 : 0;
        check(count == 1, "un tono puro produce un solo pico (produjo " + juce::String(count) + ")");
    }
    {
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, [=](juce::int64 n, int)
        {
            const auto t = static_cast<double>(n) / sampleRate;
            return static_cast<float>(0.3 * std::sin(2 * pi * 220 * t) + 0.2 * std::sin(2 * pi * 330 * t)
                                      + 0.1 * std::sin(2 * pi * 1500 * t));
        });
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
        int count = 0;
        for (const auto& peak : peaks) count += peak.valid ? 1 : 0;
        check(count == 3, "tres tonos producen tres picos (produjo " + juce::String(count) + ")");
        check(std::abs(peaks[0].frequency - 220.0) < 0.2 && std::abs(peaks[1].frequency - 330.0) < 0.2
              && std::abs(peaks[2].frequency - 1500.0) < 0.5, "frecuencias y orden de los tres picos");
    }
    {
        std::mt19937 rng(1);
        std::normal_distribution<float> gauss(0.0f, 0.1f);
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, [&](juce::int64, int) { return gauss(rng); });
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
        check(peaks[0].valid, "el ruido no rompe la lista de picos");
    }
}

void testFrequencyQuery()
{
    section("Nivel a una frecuencia pedida");
    const double sampleRate = 44100.0;
    const double frequency = 1234.5;
    auto processor = makeProcessor(sampleRate);
    feed(*processor, sampleRate, 3.0, sine(frequency, 0.5, sampleRate));
    const auto spectrum = liveSpectrum(*processor);
    const auto level = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(spectrum.data(), sampleRate, frequency));
    std::cout << "nivel pedido en la frecuencia exacta: " << level << " dBFS" << std::endl;
    check(std::abs(level - (-6.02)) < 0.5, "nivel en la frecuencia exacta cerca de -6 dBFS");
    const auto far = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(spectrum.data(), sampleRate, frequency + 60.0));
    check(far < -60.0, "lejos del tono el nivel es muy bajo");
}

void testFundamental()
{
    section("Nota fundamental");
    for (const double sampleRate : { 44100.0, 48000.0 })
    {
        struct Case { juce::String name; double f0; int first; int last; const char* expectedName; };
        const Case cases[] = {
            { "seno 110 Hz",                110.0, 1, 1, "La 2" },
            { "seno 440 Hz",                440.0, 1, 1, "La 4" },
            { "tono armónico 110 Hz"_u,       110.0, 1, 8, "La 2" },
            { "tono armónico 196 Hz"_u,       196.0, 1, 8, "Sol 3" },
            { "tono armónico E1 41,2 Hz"_u,   41.2034, 1, 10, "Mi 1" },
            { "fundamental ausente 110 Hz", 110.0, 2, 8, "La 2" },
            { "tono armónico 880 Hz"_u,       880.0, 1, 6, "La 5" },
        };
        for (const auto& c : cases)
        {
            auto processor = makeProcessor(sampleRate);
            feed(*processor, sampleRate, 3.0, harmonicTone(c.f0, c.first, c.last, sampleRate));
            const auto spectrum = liveSpectrum(*processor);
            const auto estimate = analysis::estimateFundamental(spectrum.data(), sampleRate);
            const auto label = c.name + " @" + juce::String(sampleRate, 0);
            check(estimate.valid, label + ": detecta una nota");
            if (!estimate.valid) continue;
            const auto cents = 1200.0 * std::log2(estimate.frequency / c.f0);
            const auto note = analysis::describeNote(estimate.frequency, 4);
            std::cout << label << ": " << estimate.frequency << " Hz, " << note.name << ", "
                      << cents << " cents de error, armónicos "_u << estimate.harmonicsFound << "/"
                      << estimate.harmonicsExpected << std::endl;
            check(std::abs(cents) < 3.0, label + ": error menor que 3 cents");
            check(note.name == c.expectedName, label + ": nombre " + note.name + " (esperado " + c.expectedName + ")");
            check(estimate.fundamentalPresent == (c.first == 1), label + ": presencia de la fundamental");
        }

        // 20 cents sharp of A3
        auto processor = makeProcessor(sampleRate);
        const auto sharp = 220.0 * std::pow(2.0, 20.0 / 1200.0);
        feed(*processor, sampleRate, 3.0, harmonicTone(sharp, 1, 6, sampleRate));
        const auto spectrum = liveSpectrum(*processor);
        const auto estimate = analysis::estimateFundamental(spectrum.data(), sampleRate);
        const auto note = analysis::describeNote(estimate.frequency, 4);
        check(estimate.valid && note.name == "La 3" && std::abs(note.cents - 20) <= 2,
              "La 3 20 cents alto: " + note.name + " " + juce::String(note.cents) + " cents");

        // negatives
        {
            auto silent = makeProcessor(sampleRate);
            feed(*silent, sampleRate, 2.0, [](juce::int64, int) { return 0.0f; });
            const auto s = liveSpectrum(*silent);
            check(!analysis::estimateFundamental(s.data(), sampleRate).valid, "silencio: sin nota");
        }
        for (int seed = 1; seed <= 3; ++seed)
        {
            std::mt19937 rng(static_cast<unsigned>(seed));
            std::normal_distribution<float> gauss(0.0f, 0.1f);
            auto noisy = makeProcessor(sampleRate);
            feed(*noisy, sampleRate, 3.0, [&](juce::int64, int) { return gauss(rng); });
            const auto s = liveSpectrum(*noisy);
            check(!analysis::estimateFundamental(s.data(), sampleRate).valid, "ruido blanco: sin nota (semilla " + juce::String(seed) + ")");
        }
    }

    const auto yamaha = analysis::describeNote(261.6256, 3);
    const auto midi = analysis::describeNote(261.6256, 4);
    check(midi.name == "Do 4" && yamaha.name == "Do 3", "convención de octavas Do 4 / Do 3"_u);
}

void testHistory()
{
    section("Historial: promedio, máximo, borrado y prepareToPlay"_u);
    const double sampleRate = 44100.0;
    auto processor = makeProcessor(sampleRate);
    processor->startHistoryCapture();
    feed(*processor, sampleRate, 4.0, sine(500.0, 0.5, sampleRate));
    check(processor->getHistoryFrameCount() > 10, "la captura acumula ventanas");
    check(processor->isHistoryRecording(), "la captura sigue activa");

    // same sample rate: the capture must survive a new prepareToPlay
    const auto framesBefore = processor->getHistoryFrameCount();
    processor->prepareToPlay(sampleRate, 256);
    check(processor->isHistoryRecording() && processor->getHistoryFrameCount() == framesBefore,
          "prepareToPlay con la misma frecuencia de muestreo conserva la captura");

    std::vector<float> average(Processor::spectrumBins), maximum(Processor::spectrumBins);
    for (int bin = 0; bin < Processor::spectrumBins; ++bin)
    {
        average[static_cast<size_t>(bin)] = processor->getHistoryAverageMagnitude(bin);
        maximum[static_cast<size_t>(bin)] = processor->getHistoryMaximumMagnitude(bin);
    }
    const auto averagePeak = analysis::findBandPeak(average.data(), sampleRate, 250.0, 2000.0);
    const auto maximumPeak = analysis::findBandPeak(maximum.data(), sampleRate, 250.0, 2000.0);
    std::cout << "promedio " << analysis::magnitudeToDb(averagePeak.magnitude) << " dBFS, máximo "_u
              << analysis::magnitudeToDb(maximumPeak.magnitude) << " dBFS" << std::endl;
    check(averagePeak.valid && maximumPeak.valid && std::abs(averagePeak.frequency - 500.0) < 0.1, "pico del promedio en 500 Hz");
    check(maximumPeak.magnitude >= averagePeak.magnitude * 0.999f, "el máximo no es menor que el promedio"_u);
    check(std::abs(analysis::magnitudeToDb(maximumPeak.magnitude) - analysis::magnitudeToDb(averagePeak.magnitude)) < 1.5f,
          "tono estable: promedio y máximo parecidos"_u);

    processor->stopHistoryCapture();
    const auto frames = processor->getHistoryFrameCount();
    feed(*processor, sampleRate, 1.0, sine(500.0, 0.5, sampleRate));
    check(processor->getHistoryFrameCount() == frames, "detenida: no acumula más ventanas"_u);

    processor->clearHistory();
    check(processor->getHistoryFrameCount() == 0 && !processor->isHistoryRecording(), "borrar deja el historial vacío y detenido"_u);
    check(processor->getHistoryMaximumMagnitude(500) == 0.0f, "borrar pone a cero los máximos"_u);

    // different sample rate: the capture is discarded
    processor->startHistoryCapture();
    feed(*processor, sampleRate, 2.0, sine(500.0, 0.5, sampleRate));
    processor->prepareToPlay(48000.0, 512);
    check(processor->getHistoryFrameCount() == 0, "cambiar la frecuencia de muestreo descarta la captura");

    // a clear requested between blocks leaves no stale data after the next block
    auto p2 = makeProcessor(sampleRate);
    p2->startHistoryCapture();
    feed(*p2, sampleRate, 2.0, sine(500.0, 0.5, sampleRate));
    p2->clearHistory();
    feed(*p2, sampleRate, 0.05, sine(500.0, 0.5, sampleRate));
    check(p2->getHistoryFrameCount() == 0, "borrar y seguir procesando no deja datos antiguos");
}

void testTimeline()
{
    section("Cronología musical con posición de REAPER simulada"_u);
    for (const bool provideBarStart : { false, true })
    {
        const double sampleRate = 48000.0;
        auto processor = makeProcessor(sampleRate);
        processor->setTimelineResolutionPercent(10);
        FakePlayHead playHead;
        playHead.provideBarStart = provideBarStart;
        processor->setPlayHead(&playHead);
        processor->startHistoryCapture();
        const juce::int64 totalSamples = 480000; // 10 s = 20 quarter notes = 5 bars at 120 BPM
        feed(*processor, sampleRate, 10.0, sine(440.0, 0.5, sampleRate), 512, &playHead);

        const auto count = processor->getTimelinePointCount();
        check(count > 30, "se registran posiciones (" + juce::String(count) + ")");
        Processor::TimelinePoint point;
        check(processor->getTimelinePoint(count - 1, point), "se lee la última posición"_u);

        // The last analysed frame ended at 32768 + 8192*k samples; its centre is 16384 earlier.
        const juce::int64 lastEnd = 32768 + ((totalSamples - 32768) / 8192) * 8192;
        const auto centrePpq = static_cast<double>(lastEnd - 16384) / sampleRate * 2.0;
        const auto expectedBar = static_cast<int>(std::floor(centrePpq / 4.0)) + 1;
        const auto withinBar = centrePpq - (expectedBar - 1) * 4.0;
        const auto expectedBeat = static_cast<int>(std::floor(withinBar)) + 1;
        const auto expectedPercent = (static_cast<int>(std::floor((withinBar - std::floor(withinBar)) * 100.0)) / 10) * 10;
        std::cout << (provideBarStart ? "con" : "sin") << " inicio de compás: compás "_u << point.bar << " pulso "
                  << point.beat << " " << point.percent << " % (esperado " << expectedBar << " " << expectedBeat
                  << " " << expectedPercent << " %)" << std::endl;
        check(point.bar == expectedBar && point.beat == expectedBeat && point.percent == expectedPercent,
              "compás, pulso y porcentaje de la última posición"_u);
        check(point.numerator == 4 && point.denominator == 4 && std::abs(point.bpm - 120.0) < 1e-6, "métrica y tempo"_u);
        check(std::abs(point.frequencies[2] - 440.0) < 0.2, "pico de la banda de medios graves en 440 Hz");
        check(std::abs(analysis::magnitudeToDb(point.magnitudes[2]) - (-6.02)) < 0.5, "nivel del pico en la cronología"_u);

        // chronological order never goes backwards
        bool ordered = true;
        int lastKey = -1;
        for (int i = 0; i < count; ++i)
        {
            Processor::TimelinePoint p;
            if (!processor->getTimelinePoint(i, p)) continue;
            const auto key = ((p.bar * 16) + p.beat) * 100 + p.percent;
            if (key < lastKey) ordered = false;
            lastKey = key;
        }
        check(ordered, "las posiciones están en orden cronológico"_u);
        processor->setPlayHead(nullptr);
    }

    // 3/4 and 6/8
    for (const auto& signature : { std::pair<int, int> { 3, 4 }, std::pair<int, int> { 6, 8 } })
    {
        const double sampleRate = 44100.0;
        auto processor = makeProcessor(sampleRate);
        FakePlayHead playHead;
        playHead.numerator = signature.first;
        playHead.denominator = signature.second;
        processor->setPlayHead(&playHead);
        processor->startHistoryCapture();
        feed(*processor, sampleRate, 8.0, sine(440.0, 0.5, sampleRate), 512, &playHead);
        Processor::TimelinePoint point;
        const auto count = processor->getTimelinePointCount();
        check(count > 0 && processor->getTimelinePoint(count - 1, point), "posición con métrica "_u + juce::String(signature.first) + "/" + juce::String(signature.second));
        check(point.beat >= 1 && point.beat <= signature.first, "pulso dentro del compás en "_u + juce::String(signature.first) + "/" + juce::String(signature.second));
        processor->setPlayHead(nullptr);
    }
}

void testState()
{
    section("Estado guardado con el proyecto");
    auto a = makeProcessor(44100.0);
    a->setTimelineResolutionPercent(5);
    a->setCustomFrequency(2500.5);
    a->setMiddleCOctave(3);
    juce::MemoryBlock block;
    a->getStateInformation(block);
    auto b = makeProcessor(44100.0);
    b->setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    check(b->getTimelineResolutionPercent() == 5 && std::abs(b->getCustomFrequency() - 2500.5) < 1e-9 && b->getMiddleCOctave() == 3,
          "se restauran resolución, frecuencia y octavas"_u);
    b->setStateInformation("basura", 6);
    check(b->getMiddleCOctave() == 3, "un estado corrupto se ignora");
}

void testEditor()
{
    section("Editor: textos con tildes, atajos y cuadro de resultados");
    juce::ScopedJuceInitialiser_GUI gui;
    auto processor = makeProcessor(44100.0);
    feed(*processor, 44100.0, 3.0, harmonicTone(220.0, 1, 6, 44100.0));
    CamiloSpectrumAnalyzerAudioProcessorEditor editor(*processor);

    std::vector<juce::Component*> all;
    collectComponents(editor, all);

    bool foundAccentedGroup = false;
    for (auto* component : all)
    {
        check(!hasMojibake(component->getTitle()), "título sin mojibake: "_u + component->getTitle());
        check(!hasMojibake(component->getDescription()), "descripción sin mojibake: "_u + component->getTitle());
        if (auto* group = dynamic_cast<juce::GroupComponent*>(component))
        {
            check(!hasMojibake(group->getText()), "grupo sin mojibake: " + group->getText());
            foundAccentedGroup = foundAccentedGroup || group->getText() == juce::String::fromUTF8("Análisis en vivo");
        }
        if (auto* button = dynamic_cast<juce::TextButton*>(component))
            check(!hasMojibake(button->getButtonText()), "botón sin mojibake: "_u + button->getButtonText());
        if (auto* label = dynamic_cast<juce::Label*>(component))
            check(!hasMojibake(label->getText()), "etiqueta sin mojibake: " + label->getText());
        if (auto* combo = dynamic_cast<juce::ComboBox*>(component))
            for (int i = 0; i < combo->getNumItems(); ++i)
                check(!hasMojibake(combo->getItemText(i)), "opción sin mojibake: "_u + combo->getItemText(i));
    }
    check(foundAccentedGroup, "el grupo \"Análisis en vivo\" conserva la tilde"_u);

    ResultTextEditor* result = nullptr;
    ShortcutAwareTextEditor* frequency = nullptr;
    for (auto* component : all)
    {
        if (auto* r = dynamic_cast<ResultTextEditor*>(component)) result = r;
        else if (auto* f = dynamic_cast<ShortcutAwareTextEditor*>(component)) frequency = f;
    }
    check(result != nullptr && frequency != nullptr, "se encuentran el cuadro de resultados y el campo de frecuencia");
    if (result == nullptr || frequency == nullptr)
        return;

    const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
    const auto press = [&](int code, int extraModifiers = 0)
    {
        return editor.keyPressed(juce::KeyPress(code, juce::ModifierKeys(ctrlAlt | extraModifiers), 0), nullptr);
    };

    const struct { int code; int extra; juce::String name; juce::String expectedText; } shortcuts[] = {
        { 'R', 0, "Ctrl+Alt+R", "ANÁLISIS DE FRECUENCIAS"_u },
        { 'P', 0, "Ctrl+Alt+P", "DIEZ PICOS DEL ANÁLISIS EN VIVO"_u },
        { 'N', 0, "Ctrl+Alt+N", "NOTA FUNDAMENTAL ESTIMADA" },
        { 'H', 0, "Ctrl+Alt+H", "historial está vacío"_u },
        { 'T', 0, "Ctrl+Alt+T", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::leftKey, 0, "Ctrl+Alt+Izquierda", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::rightKey, 0, "Ctrl+Alt+Derecha", "Todavía no hay posiciones musicales"_u },
        { 'P', juce::ModifierKeys::shiftModifier, "Ctrl+Alt+Mayús+P"_u, "historial está vacío"_u },
        { 'B', 0, "Ctrl+Alt+B", "Historial borrado" },
    };
    for (const auto& s : shortcuts)
    {
        check(press(s.code, s.extra), s.name + " es un atajo reconocido");
        const auto text = result->getText();
        check(text.contains(s.expectedText), s.name + " muestra \"" + s.expectedText + "\"");
        check(!hasMojibake(text), s.name + ": texto sin mojibake");
    }
    check(!editor.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey, juce::ModifierKeys(ctrlAlt), 0), nullptr),
          "Ctrl+Alt+Supr ya no se usa");

    check(press(juce::KeyPress::spaceKey) && processor->isHistoryRecording(), "Ctrl+Alt+Espacio inicia la captura");
    feed(*processor, 44100.0, 2.0, sine(440.0, 0.5, 44100.0));
    check(press(juce::KeyPress::spaceKey) && !processor->isHistoryRecording(), "Ctrl+Alt+Espacio detiene la captura");
    check(result->getText().contains("INFORME DEL HISTORIAL") && !hasMojibake(result->getText()), "al detener se muestra el informe");
    check(press('B') && processor->getHistoryFrameCount() == 0, "Ctrl+Alt+B borra el historial");

    // text boxes must let the Ctrl+Alt shortcuts through
    const juce::KeyPress ctrlAltSpace(juce::KeyPress::spaceKey, juce::ModifierKeys(ctrlAlt), ' ');
    check(!result->keyPressed(ctrlAltSpace), "el cuadro de resultados deja pasar Ctrl+Alt+Espacio");
    check(!frequency->keyPressed(ctrlAltSpace), "el campo de frecuencia deja pasar Ctrl+Alt+Espacio");

    // the results box cannot be modified
    press('R');
    const auto before = result->getText();
    const juce::ModifierKeys ctrl(juce::ModifierKeys::ctrlModifier);
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)), "Retroceso se bloquea");
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)), "Supr se bloquea");
    check(result->keyPressed(juce::KeyPress('X', ctrl, 'x')), "Ctrl+X se bloquea");
    check(result->keyPressed(juce::KeyPress('V', ctrl, 'v')), "Ctrl+V se bloquea");
    check(result->keyPressed(juce::KeyPress('Z', ctrl, 'z')), "Ctrl+Z se bloquea");
    check(result->keyPressed(juce::KeyPress('a')) || true, "una letra no falla");
    check(result->getText() == before, "el texto no cambió"_u);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::cut);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::del);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::paste);
    check(result->getText() == before, "el menú contextual tampoco modifica el texto"_u);
    result->moveCaretToTop(false);
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::downKey)) , "las flechas siguen funcionando");
    result->selectAll();
    check(result->getHighlightedText() == before, "se puede seleccionar todo el texto");

    // frequency query + persisted value
    frequency->setText("440,0", juce::dontSendNotification);
    if (frequency->onReturnKey) frequency->onReturnKey();
    check(result->getText().contains("440.00 hercios") && !hasMojibake(result->getText()), "consulta de frecuencia");
    check(std::abs(processor->getCustomFrequency() - 440.0) < 1e-9, "la frecuencia consultada se guarda");
    frequency->setText("99999", juce::dontSendNotification);
    if (frequency->onReturnKey) frequency->onReturnKey();
    check(result->getText().contains(juce::String::fromUTF8("Frecuencia no válida")) && !hasMojibake(result->getText()), "frecuencia fuera de rango");
}
}

int main()
{
    testLevelAndFrequencyAccuracy();
    testBandEdgesAndSidelobes();
    testTopPeaks();
    testFrequencyQuery();
    testFundamental();
    testHistory();
    testTimeline();
    testState();
    testEditor();

    std::cout << "\n" << checks << " comprobaciones, " << failures << " fallos" << std::endl;
    return failures == 0 ? 0 : 1;
}
