# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo 0.1

Esta primera base incluye:

- Análisis FFT en tiempo real con una ventana de 2048 muestras.
- Búsqueda de la frecuencia dominante entre 20 Hz y 20 kHz.
- Estimación del nivel de esa frecuencia en dBFS.
- Botón «Leer análisis» y atajo de teclado R.
- Opción para actualizar periódicamente el texto del resultado.
- Controles con títulos y descripciones de accesibilidad de JUCE.

## Limitaciones conocidas

- La señal de entrada se combina a mono para este primer análisis. Todavía no hay medición independiente de izquierda y derecha.
- Esta versión no incluye todavía una gráfica visual, medidores Peak/RMS independientes ni historial de picos.
- La actualización automática cambia el texto del resultado, pero no obliga a NVDA a anunciarlo en voz alta. Se evita generar anuncios constantes que puedan saturar el lector.
- La compatibilidad real con NVDA debe probarse dentro de REAPER. Los nombres y descripciones de los controles son una base de accesibilidad, no una certificación.

## Compilación

Cada push a la rama `main`, o una ejecución manual desde la pestaña Actions, inicia una compilación Windows x64. El flujo genera el archivo:

`Camilo-Spectrum-Analyzer-Windows-x64.zip`

El ZIP contiene el paquete VST3. Se descarga desde la ejecución correspondiente en GitHub Actions, sección Artifacts.

## Requisitos y licencia

El proyecto utiliza JUCE 8.0.6 mediante CMake FetchContent. JUCE se distribuye bajo opciones de licencia AGPLv3 o comercial. Antes de redistribuir versiones compiladas, hay que revisar las condiciones aplicables y mantener los avisos de licencia correspondientes.

## Próximos pasos

1. Conseguir una compilación limpia en GitHub Actions.
2. Instalar y probar el VST3 en REAPER.
3. Comprobar navegación y lectura con NVDA.
4. Mejorar el modelo de anuncios accesibles antes de añadir más indicadores.
5. Añadir análisis estéreo L/R, Peak, RMS y retención de picos.
