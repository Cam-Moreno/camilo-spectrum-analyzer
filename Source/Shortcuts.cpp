#include "Shortcuts.h"
#include "Utf8.h"

namespace shortcuts
{
juce::String profileName(int profile)
{
    switch (profile)
    {
        case 1:  return "Ctrl+Alt+Mayús"_u;
        case 2:  return "Ctrl+Mayús"_u;
        default: return "Ctrl+Alt";
    }
}

juce::String modifierPrefix(int profile) { return profileName(profile) + "+"; }

bool matchesModifiers(const juce::ModifierKeys& modifiers, int profile)
{
    switch (profile)
    {
        case 1:  return modifiers.isCtrlDown() && modifiers.isAltDown() && modifiers.isShiftDown();
        case 2:  return modifiers.isCtrlDown() && modifiers.isShiftDown() && !modifiers.isAltDown();
        default: return modifiers.isCtrlDown() && modifiers.isAltDown() && !modifiers.isShiftDown();
    }
}

const std::vector<Shortcut>& all()
{
    static const std::vector<Shortcut> table
    {
        { Action::liveSummary,     'R', "R", "Lectura en vivo"_u, "Resumen del análisis en vivo"_u },
        { Action::liveTopPeaks,    'P', "P", "Lectura en vivo"_u, "Los diez picos actuales"_u },
        { Action::fundamentalNote, 'N', "N", "Lectura en vivo"_u, "Nota fundamental"_u },
        { Action::focusFrequency,  'F', "F", "Lectura en vivo"_u, "Ir al campo de frecuencia (escribe los hercios y pulsa Enter)"_u },

        { Action::toggleCapture,   juce::KeyPress::spaceKey, "Espacio", "Captura"_u, "Iniciar la captura o detenerla (al detenerla se lee el informe)"_u },
        { Action::historyReport,   'H', "H", "Captura"_u, "Informe de la captura"_u },
        { Action::historyPeaks,    'J', "J", "Captura"_u, "Picos de la captura"_u },
        { Action::clearHistory,    'B', "B", "Captura"_u, "Borrar la captura"_u },

        { Action::readTimeline,    'T', "T", "Cronología"_u, "Leer la posición actual (pulso, compás o porción, según lo último que usaste)"_u },
        { Action::previousBeat,    juce::KeyPress::leftKey,   "Flecha izquierda", "Cronología"_u, "Pulso anterior"_u },
        { Action::nextBeat,        juce::KeyPress::rightKey,  "Flecha derecha",   "Cronología"_u, "Pulso siguiente"_u },
        { Action::previousBar,     juce::KeyPress::upKey,     "Flecha arriba",    "Cronología"_u, "Compás anterior (resumen del compás)"_u },
        { Action::nextBar,         juce::KeyPress::downKey,   "Flecha abajo",     "Cronología"_u, "Compás siguiente (resumen del compás)"_u },
        { Action::previousPoint,   juce::KeyPress::pageUpKey, "Re Pág"_u,           "Cronología"_u, "Porción anterior (el detalle más fino)"_u },
        { Action::nextPoint,       juce::KeyPress::pageDownKey, "Av Pág"_u,         "Cronología"_u, "Porción siguiente (el detalle más fino)"_u },
        { Action::firstPoint,      juce::KeyPress::homeKey,   "Inicio",           "Cronología"_u, "Primera posición"_u },
        { Action::lastPoint,       juce::KeyPress::endKey,    "Fin",              "Cronología"_u, "Última posición"_u },
        { Action::focusGoToBar,    'G', "G", "Cronología"_u, "Ir al campo «Ir al compás» (escribe el número y pulsa Enter)"_u },

        { Action::tabLive,         '1', "1", "Pestañas y ayuda"_u, "Pestaña En vivo"_u },
        { Action::tabCapture,      '2', "2", "Pestañas y ayuda"_u, "Pestaña Captura"_u },
        { Action::tabSettings,     '3', "3", "Pestañas y ayuda"_u, "Pestaña Ajustes"_u },
        { Action::tabHelp,         '4', "4", "Pestañas y ayuda"_u, "Pestaña Ayuda"_u },
        { Action::help,            'A', "A", "Pestañas y ayuda"_u, "Abrir y leer la ayuda"_u },
        { Action::diagnostics,     'D', "D", "Pestañas y ayuda"_u, "Diagnóstico del plugin"_u },

        { Action::repeatReading,   'E', "E", "Voz y resultados"_u, "Repetir la última lectura"_u },
        { Action::stopSpeech,      'S', "S", "Voz y resultados"_u, "Callar la voz ahora mismo"_u },
        { Action::toggleConcise,   'M', "M", "Voz y resultados"_u, "Alternar entre lecturas completas y concisas"_u },
        { Action::copyResult,      'C', "C", "Voz y resultados"_u, "Copiar el resultado al portapapeles"_u },
        { Action::saveReport,      'I', "I", "Voz y resultados"_u, "Guardar el resultado en un archivo de texto y abrirlo"_u },
    };
    return table;
}

const Shortcut* find(const juce::KeyPress& key, int profile)
{
    if (!matchesModifiers(key.getModifiers(), profile))
        return nullptr;

    auto code = key.getKeyCode();
    if (code >= 'a' && code <= 'z')
        code = static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code)));

    for (const auto& entry : all())
        if (entry.keyCode == code)
            return &entry;

    return nullptr;
}

juce::String keysText(const Shortcut& shortcut, int profile)
{
    return modifierPrefix(profile) + shortcut.keyName;
}

juce::String makeHelpText(int profile)
{
    const auto prefix = modifierPrefix(profile);
    juce::String text;
    text << "AYUDA\n\n"_u
         << "El plugin tiene cuatro pestañas: En vivo, Captura, Ajustes y Ayuda. "_u
         << "Debajo de ellas, el cuadro de resultados muestra la última lectura, y NVDA la lee en voz alta. "_u
         << "Con el foco en una pestaña, las flechas izquierda y derecha pasan a la anterior o la siguiente. "_u
         << "Todos los atajos funcionan desde cualquier pestaña.\n\n"_u
         << "CÓMO TRABAJAR\n"_u
         << "1. Con el audio sonando, en la pestaña En vivo pide un resumen ("_u << prefix << "R), los picos (" << prefix << "P) o la nota (" << prefix << "N).\n"_u
         << "2. Para analizar un fragmento, inicia la captura (" << prefix << "Espacio), reproduce el fragmento y detén la captura con el mismo atajo: se lee el informe.\n"_u
         << "3. Si REAPER envía la posición musical, recorre la cronología por pulsos (flechas izquierda y derecha) o por compases (flechas arriba y abajo), "_u
         << "o salta a un compás ("_u << prefix << "G). Cada lectura de un pulso o de un compás resume lo más fuerte que sonó en él.\n"_u
         << "4. Si las lecturas son demasiado largas, pulsa " << prefix << "M para pasar a lecturas concisas, y " << prefix << "S para callar la voz al instante.\n"_u
         << "5. Para repasar un informe largo con calma, pulsa " << prefix << "I: se guarda en un archivo de texto y se abre en el programa de texto de Windows.\n"_u
         << "6. Si algo no funciona, pulsa " << prefix << "D: lee el diagnóstico y copia el texto si necesitas enviarlo.\n\n"_u
         << "ATAJOS (modificadores actuales: " << profileName(profile) << ", que se cambian en Ajustes; con el Alt izquierdo, porque el Alt derecho cuenta como AltGr)\n"_u;

    juce::String lastGroup;
    for (const auto& entry : all())
    {
        if (entry.group != lastGroup)
        {
            text << "\n" << entry.group << "\n";
            lastGroup = entry.group;
        }
        text << keysText(entry, profile) << ": " << entry.description << "\n";
    }
    return text;
}
}
