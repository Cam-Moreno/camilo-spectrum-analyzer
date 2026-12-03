# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo 0.2

Esta versión incorpora:

- Análisis FFT en tiempo real con 16384 muestras.
- Resolución nominal de aproximadamente 2,7 Hz por bin a 44,1 kHz (depende de la frecuencia de muestreo del proyecto).
- Estimación de la frecuencia de pico mediante interpolación parabólica sobre magnitudes logarítmicas.
- Frecuencia dominante independiente en graves (20–250 Hz), medios (250 Hz–4 kHz) y agudos (4–20 kHz).
- Estimación de nivel en dBFS para cada pico.
- Resultados en un editor de texto de solo lectura y enfocable, pensado para que NVDA pueda leer el contenido.
- El botón «Leer análisis» y la tecla R actualizan los resultados y llevan el foco al texto.
- Actualización periódica opcional sin mover el foco ni forzar anuncios de voz constantes.

## Limitaciones conocidas

- La entrada todavía se combina a mono; no hay análisis independiente de izquierda y derecha.
- Los picos por banda son máximos espectrales, no necesariamente la frecuencia fundamental de la nota o fuente.
- La interpolación mejora la estimación de tonos estables, pero no puede eliminar las limitaciones de la ventana FFT, el ruido, los transitorios ni la resolución temporal.
- Los niveles dBFS son estimaciones basadas en la amplitud de la FFT y la ventana Hann; deben validarse con señales de referencia.
- La compatibilidad real con NVDA debe probarse dentro de REAPER. El editor de resultados ahora es enfocable y de solo lectura, pero no se debe dar por garantizado el anuncio automático hasta probarlo.

## Compilación

Cada push a la rama `main` inicia una compilación Windows x64. El flujo genera el archivo:

`Camilo-Spectrum-Analyzer-Windows-x64.zip`

El ZIP contiene el paquete VST3. Se descarga desde la ejecución correspondiente en GitHub Actions, sección Artifacts.

## Requisitos y licencia

El proyecto utiliza JUCE 8.0.6 mediante CMake FetchContent. JUCE se distribuye bajo opciones de licencia AGPLv3 o comercial. Antes de redistribuir versiones compiladas, hay que revisar las condiciones aplicables y mantener los avisos de licencia correspondientes.

## Próximos pasos

1. Probar que NVDA pueda enfocar y leer el bloque de resultados en REAPER.
2. Validar la precisión con tonos de prueba conocidos en graves, medios y agudos.
3. Añadir análisis estéreo L/R y mediciones Peak/RMS.
4. Mejorar la estabilidad de lectura mediante promediado o retención configurable.
