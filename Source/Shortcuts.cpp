#include "Shortcuts.h"
#include "Utf8.h"

namespace shortcuts
{
const std::vector<Shortcut>& all()
{
    static const std::vector<Shortcut> table
    {
        { Action::liveSummary,       'R', false, "Ctrl+Alt+R", "Lectura en vivo"_u, "Resumen del análisis en vivo"_u },
        { Action::liveTopPeaks,      'P', false, "Ctrl+Alt+P", "Lectura en vivo"_u, "Los diez picos actuales"_u },
        { Action::fundamentalNote,   'N', false, "Ctrl+Alt+N", "Lectura en vivo"_u, "Nota fundamental"_u },
        { Action::focusFrequency,    'F', false, "Ctrl+Alt+F", "Lectura en vivo"_u, "Ir al campo de frecuencia (escribe los hercios y pulsa Enter)"_u },

        { Action::toggleCapture,     juce::KeyPress::spaceKey, false, "Ctrl+Alt+Espacio", "Captura"_u, "Iniciar la captura o detenerla"_u },
        { Action::historyReport,     'H', false, "Ctrl+Alt+H", "Captura"_u, "Informe de la captura"_u },
        { Action::historyPeaks,      'P', true,  "Ctrl+Alt+Mayús+P"_u, "Captura"_u, "Picos de la captura"_u },
        { Action::clearHistory,      'B', false, "Ctrl+Alt+B", "Captura"_u, "Borrar la captura"_u },

        { Action::readTimelinePoint, 'T', false, "Ctrl+Alt+T", "Cronología"_u, "Leer la posición seleccionada"_u },
        { Action::previousPoint,     juce::KeyPress::leftKey,  false, "Ctrl+Alt+Flecha izquierda", "Cronología"_u, "Posición anterior"_u },
        { Action::nextPoint,         juce::KeyPress::rightKey, false, "Ctrl+Alt+Flecha derecha", "Cronología"_u, "Posición siguiente"_u },
        { Action::firstPoint,        juce::KeyPress::homeKey,  false, "Ctrl+Alt+Inicio", "Cronología"_u, "Primera posición"_u },
        { Action::lastPoint,         juce::KeyPress::endKey,   false, "Ctrl+Alt+Fin", "Cronología"_u, "Última posición"_u },
        { Action::focusGoToBar,      'G', false, "Ctrl+Alt+G", "Cronología"_u, "Ir al campo «Ir al compás» (escribe el número y pulsa Enter)"_u },

        { Action::tabLive,           '1', false, "Ctrl+Alt+1", "Pestañas y ayuda"_u, "Pestaña En vivo"_u },
        { Action::tabCapture,        '2', false, "Ctrl+Alt+2", "Pestañas y ayuda"_u, "Pestaña Captura"_u },
        { Action::tabSettings,       '3', false, "Ctrl+Alt+3", "Pestañas y ayuda"_u, "Pestaña Ajustes"_u },
        { Action::tabHelp,           '4', false, "Ctrl+Alt+4", "Pestañas y ayuda"_u, "Pestaña Ayuda"_u },
        { Action::help,              'A', false, "Ctrl+Alt+A", "Pestañas y ayuda"_u, "Abrir y leer la ayuda"_u },
        { Action::diagnostics,       'D', false, "Ctrl+Alt+D", "Pestañas y ayuda"_u, "Diagnóstico del plugin"_u },
        { Action::repeatReading,     'E', false, "Ctrl+Alt+E", "Pestañas y ayuda"_u, "Repetir la última lectura"_u },
        { Action::copyResult,        'C', false, "Ctrl+Alt+C", "Pestañas y ayuda"_u, "Copiar el resultado al portapapeles"_u },
    };
    return table;
}

const Shortcut* find(const juce::KeyPress& key)
{
    const auto modifiers = key.getModifiers();
    if (!modifiers.isCtrlDown() || !modifiers.isAltDown())
        return nullptr;

    auto code = key.getKeyCode();
    if (code >= 'a' && code <= 'z')
        code = static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code)));

    for (const auto& entry : all())
        if (entry.keyCode == code && entry.shift == modifiers.isShiftDown())
            return &entry;

    return nullptr;
}

juce::String makeHelpText()
{
    juce::String text;
    text << "AYUDA\n\n"_u
         << "El plugin tiene cuatro pestañas: En vivo, Captura, Ajustes y Ayuda. "_u
         << "Debajo de ellas, el cuadro de resultados muestra la última lectura, y NVDA la lee en voz alta. "_u
         << "Con NVDA, Tab recorre los controles; todos los atajos funcionan desde cualquier pestaña.\n\n"_u
         << "CÓMO TRABAJAR\n"_u
         << "1. Con el audio sonando, en la pestaña En vivo pide un resumen (Ctrl+Alt+R), los picos (Ctrl+Alt+P) o la nota (Ctrl+Alt+N).\n"_u
         << "2. Para analizar un fragmento, inicia la captura (Ctrl+Alt+Espacio), reproduce el fragmento y detén la captura con el mismo atajo: se lee el informe.\n"_u
         << "3. Si REAPER envía la posición musical, recorre la cronología con las flechas (Ctrl+Alt+Flecha izquierda o derecha) o salta a un compás (Ctrl+Alt+G).\n"_u
         << "4. Si algo no funciona, pulsa Ctrl+Alt+D: lee el diagnóstico y copia el texto si necesitas enviarlo.\n\n"_u
         << "ATAJOS (con el Alt izquierdo; el Alt derecho no cuenta como Ctrl+Alt)\n"_u;

    juce::String lastGroup;
    for (const auto& entry : all())
    {
        if (entry.group != lastGroup)
        {
            text << "\n" << entry.group << "\n";
            lastGroup = entry.group;
        }
        text << entry.keys << ": " << entry.description << "\n";
    }
    return text;
}
}
