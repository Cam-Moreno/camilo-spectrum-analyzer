# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo con análisis en vivo, historial acumulado y pruebas automáticas

### Lectura directa con NVDA

El paquete incluye la biblioteca oficial NVDA Controller Client de NV Access. El plugin carga la DLL desde su propia carpeta VST3 y usa la API `nvdaController_testIfRunning` y `nvdaController_speakText` para enviar las lecturas directamente a NVDA. No depende de que NVDA pueda inspeccionar los controles gráficos del plugin. Cada lectura se muestra primero en el cuadro de resultados y se envía a NVDA unos 150 ms después, para que el anuncio del cambio de foco no la interrumpa.

Comandos cuando la ventana del plugin tiene el foco (usa el Alt izquierdo: en Windows, la tecla Alt derecha se interpreta como AltGr y no cuenta como Ctrl+Alt):

- `Ctrl+Alt+R`: leer el resumen del análisis en vivo.
- `Ctrl+Alt+P`: leer los diez picos actuales.
- `Ctrl+Alt+N`: estimar la nota fundamental.
- `Ctrl+Alt+F`: enfocar el campo de frecuencia; escribe los hercios y pulsa Enter.
- `Ctrl+Alt+Espacio`: iniciar una captura nueva o detener la captura activa (al detenerla se lee el informe).
- `Ctrl+Alt+H`: leer el informe del historial.
- `Ctrl+Alt+Mayús+P`: leer los picos históricos.
- `Ctrl+Alt+T`: leer la posición musical seleccionada en la cronología.
- `Ctrl+Alt+Flecha izquierda/derecha`: recorrer las posiciones cronológicas anteriores o siguientes.
- `Ctrl+Alt+B`: borrar el historial. (`Ctrl+Alt+Suprimir` no puede usarse: Windows lo reserva.)

Los atajos funcionan también con el foco en el cuadro de resultados o en el campo de frecuencia. Si REAPER se queda con alguna combinación antes de que llegue al plugin, activa en la ventana del efecto la opción de enviar todo el teclado al plugin; las acciones siguen disponibles con Tab y Enter en los botones.

El cuadro de resultados conserva el cursor de texto para que NVDA pueda recorrerlo; se puede seleccionar y copiar, pero no se puede modificar (ni con teclado ni desde el menú contextual).

### Interfaz

Cuatro bloques: análisis en vivo, frecuencia y afinación, captura e historial, y resultados. La ventana es redimensionable. La resolución temporal de la cronología, la última frecuencia consultada y la numeración de octavas se guardan con el proyecto.

**Numeración de octavas.** Por defecto el Do central (MIDI 60, 261,63 Hz) se llama "Do 4", como en el estándar MIDI. Los teclados Yamaha lo llaman "Do 3"; hay un selector para elegir la convención.

### Historial acumulado

Mientras la captura está activa, el hilo de audio acumula cada ventana espectral suavizada mediante sumas y máximos por bin. Si REAPER proporciona posición musical (PPQ y tempo), se registra además una cronología con compás, pulso y porcentaje dentro del pulso, con el pico de cada una de las seis bandas. Admite hasta 2048 posiciones.

- **La precisión temporal es limitada.** Cada lectura del espectro abarca unos 743 ms a 44,1 kHz y llega cada 186 ms. A 120 BPM, una lectura equivale a casi un pulso y medio, y llega aproximadamente cada 37 % de pulso. Por eso elegir 1 % o 5 % no aumenta la resolución real: la mayoría de las posiciones quedarán sin lectura. La posición registrada corresponde al centro de la ventana de análisis.
- **Número de compás.** El wrapper VST3 de JUCE no recibe el número de compás del host, así que se calcula a partir del PPQ suponiendo una métrica constante y que el compás 1 empieza en el PPQ 0. Los cambios de tempo no afectan, pero sí los cambios de compás y el desfase de inicio de proyecto de REAPER. Contrasta el compás con la regla de REAPER.
- El promedio es una media temporal de magnitudes espectrales, no una medición RMS. El máximo es un peak-hold por frecuencia y puede combinar instantes distintos.
- Borrar, iniciar y detener son seguros frente al hilo de audio: si un borrado coincide con una ventana en proceso, el hilo de audio repite el borrado en el siguiente bloque.
- Si REAPER vuelve a preparar el plugin con la misma frecuencia de muestreo, la captura se conserva; solo se descarta si cambia la frecuencia de muestreo.
- El historial vive en memoria; no se guarda en el proyecto.
- Si el host no comunica PPQ y tempo, la cronología musical no se registra; el historial acumulado sí.

### Análisis espectral

- FFT de 32768 muestras, solapamiento del 75 % (nueva lectura cada 8192 muestras).
- Resolución nominal de unos 1,35 Hz por bin a 44,1 kHz y 1,46 Hz a 48 kHz.
- Ventana Hann sin normalizar (ganancia coherente 0,5). Un seno de amplitud 1 da 0 dBFS.
- Frecuencia del pico por interpolación parabólica en magnitudes logarítmicas; el nivel se corrige dividiendo por la respuesta exacta de la ventana Hann en el desplazamiento estimado. En las pruebas, el error de frecuencia es menor que 0,02 bins y el de nivel menor que 0,05 dB para tonos estables.
- Los picos de una banda son máximos locales: la falda o un lóbulo lateral de un pico de otra banda no se informa como pico. La lista de diez picos ignora lo que esté más de 45 dB por debajo del pico más fuerte, así que un tono puro da un solo pico.
- L y R se analizan por separado y se combinan por potencia. Una señal presente en un solo canal se lee unos 3 dB más baja.
- La frecuencia consultada se interpola entre bins; no es un pico.
- Suavizado exponencial corto entre ventanas.

### Nota fundamental

Se buscan los picos que destacan claramente sobre el suelo de ruido y se prueban como fundamentales los submúltiplos de los picos más fuertes. Gana el candidato con más armónicos presentes, y su frecuencia se refina con esos armónicos. Funciona bien con una nota estable y aislada (también si falta la fundamental); no es un detector polifónico, y con acordes, percusión o ruido puede fallar o decir que no hay nota. Con ruido blanco o silencio no devuelve ninguna nota. El informe indica cuántos armónicos se encontraron.

## Pruebas automáticas

`Tests/AnalyzerTests.cpp` comprueba, sin host ni tarjeta de sonido: precisión de frecuencia y nivel (44,1, 48 y 96 kHz), bandas y lóbulos laterales, lista de picos, consulta de frecuencia, nota fundamental (con ruido y silencio), historial, borrado, `prepareToPlay`, cronología con una posición de REAPER simulada (4/4, 3/4 y 6/8), estado guardado, textos con tildes del editor, atajos y bloqueo de edición del cuadro de resultados.

```
cmake -S . -B build -DCAMILO_BUILD_TESTS=ON
cmake --build build --target CamiloAnalyzerTests
./build/CamiloAnalyzerTests
```

GitHub Actions ejecuta estas pruebas en un trabajo aparte (`analysis-tests`) en Linux. No dependen de Windows ni de REAPER.

## Compilación

Cada push a `main` inicia una compilación Windows x64. GitHub Actions descarga la biblioteca oficial NVDA Controller Client (versión indicada en `NVDA_CONTROLLER_VERSION`), muestra su SHA256 en el registro, la incorpora al paquete VST3 y genera `Camilo-Spectrum-Analyzer-Windows-x64.zip`. Para fijar la descarga, copia el SHA256 del registro en `NVDA_CONTROLLER_SHA256`. Si la descarga falla, cambia `NVDA_CONTROLLER_VERSION` por una versión publicada de NVDA.

Instalación: extrae el ZIP y copia la carpeta `Camilo Spectrum Analyzer.vst3` a `C:\Program Files\Common Files\VST3`. Después vuelve a escanear los plugins en REAPER.

## Licencias

El proyecto utiliza JUCE 8.0.6, distribuido bajo AGPLv3 o licencia comercial. La biblioteca NVDA Controller Client se distribuye bajo LGPL 2.1. Revisa las condiciones de ambas licencias antes de redistribuir el plugin.

## Validación pendiente (requiere Windows, REAPER y NVDA)

1. Confirmar la lectura directa de NVDA dentro de REAPER, incluida la pausa de 150 ms tras mostrar el resultado.
2. Comprobar que los atajos `Ctrl+Alt+…` llegan al plugin con la ventana enfocada (y, si no, que la opción de teclado de REAPER lo resuelve).
3. Comprobar que NVDA pronuncia correctamente las tildes y las eñes de los títulos y descripciones.
4. Contrastar el número de compás con la regla de REAPER en un proyecto con cambios de compás o desfase de inicio.
5. Probar con música real: acordes, percusión, ruido y señales estéreo fuera de fase.
