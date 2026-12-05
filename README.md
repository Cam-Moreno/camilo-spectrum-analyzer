# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo con análisis en vivo, historial acumulado y pruebas automáticas

### Lectura directa con NVDA

El paquete incluye la biblioteca oficial NVDA Controller Client de NV Access. El plugin carga la DLL desde su propia carpeta VST3 y usa la API `nvdaController_testIfRunning`, `nvdaController_cancelSpeech` y `nvdaController_speakText` para enviar las lecturas directamente a NVDA. No depende de que NVDA pueda inspeccionar los controles gráficos del plugin.

- Cada lectura se muestra primero en el cuadro de resultados y se envía a NVDA unos 150 ms después, para que el anuncio del cambio de foco no la interrumpa.
- Las lecturas se envían desde un hilo propio, así que un NVDA lento o colgado no puede congelar la interfaz de REAPER. Si llegan varias lecturas seguidas, solo se dice la última, y antes de cada una se interrumpe lo que NVDA siga diciendo. Al cerrar la ventana, el plugin espera como máximo 1,5 s a ese hilo; si NVDA sigue colgado, lo deja terminar solo sin bloquear a REAPER.
- Una etiqueta de estado ("Estado de NVDA") indica si la última lectura llegó, y si no, por qué: NVDA cerrado, DLL ausente o lectura rechazada. En esos casos el aviso aparece también al principio del cuadro de resultados, que NVDA lee de forma nativa al recibir el foco.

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

## Fiabilidad y rendimiento

- **Entrada inválida.** Las muestras NaN, infinitas o fuera de ±10 000 se sustituyen (a cero o al límite) solo en la copia que se analiza; el audio que atraviesa el plugin no se modifica nunca. El informe completo indica cuántas se sustituyeron, para localizar el plugin anterior que las produce.
- **Audio ausente.** Las lecturas en vivo avisan si el plugin aún no ha recibido audio o si lleva más de 1 s sin recibirlo (transporte parado, pista silenciada o bypass), porque entonces las cifras son las del último audio recibido.
- **Datos del host.** PPQ, tempo, compás y contador de compases se validan antes de usarse (NaN, infinitos, ceros, valores enormes); un host que envíe datos absurdos no puede provocar divisiones por cero ni conversiones fuera de rango.
- **Cronología sin lecturas rotas.** La lectura de la cronología desde la interfaz usa un seqlock con las barreras de memoria necesarias también en procesadores de orden débil.
- **Coste.** Cada ventana (cada 8192 muestras) hace una sola FFT compleja para los dos canales, y el historial se acumula sin bucles de comparación atómica. Medido en una compilación optimizada (`RelWithDebInfo`) en un contenedor de un solo núcleo: carga media de CPU de aproximadamente el 0,3 %, y un pico de unos 0,65 ms en el bloque que contiene una ventana (antes de estas mejoras, unos 1,4 ms). Eso equivale a un 5,5 % del tiempo disponible con búferes de 512 muestras y a cerca del 45 % con búferes de 64 muestras a 44,1 kHz. Son cifras de una máquina concreta: ejecuta `CamiloAnalyzerTests` compilado en `RelWithDebInfo` en tu equipo para ver las tuyas. Con búferes de 64 muestras y otros plugins pesados puede convenir mover el análisis a un hilo aparte; con 128 o más, no debería hacer falta.
- Con menos de unos 4 s de audio a 8 kHz (32768 muestras) todavía no hay ninguna lectura: es la ventana de la FFT.

## Pruebas automáticas

`Tests/AnalyzerTests.cpp` comprueba, sin host ni tarjeta de sonido:

- precisión de frecuencia y nivel (44,1, 48 y 96 kHz), canales izquierdo, derecho, mono y en oposición de fase, bandas y lóbulos laterales, lista de picos, consulta de frecuencia y nota fundamental (también con ruido y silencio);
- historial, borrado, `prepareToPlay`, estado guardado y cronología con una posición de REAPER simulada (4/4, 3/4 y 6/8);
- robustez: tamaños de bloque de 1 a 65 536 muestras (con el mismo resultado en todos), frecuencias de muestreo de 8 a 384 kHz, mono, NaN, infinitos, desnormales, silencio, saturación y catorce tipos de datos absurdos del host;
- aviso de audio ausente y servicio de voz (la última lectura gana, errores visibles, backend colgado);
- concurrencia: el hilo de audio y la interfaz trabajando a la vez durante 90 s de audio simulado;
- textos con tildes del editor, atajos y bloqueo de edición del cuadro de resultados;
- coste de procesamiento (se exige solo en compilaciones optimizadas).

```
cmake -S . -B build -DCAMILO_BUILD_TESTS=ON
cmake --build build --target CamiloAnalyzerTests
./build/CamiloAnalyzerTests
```

Con sanitizers (GCC o Clang; solo se instrumenta el código del proyecto, porque instrumentar los ficheros enormes de JUCE necesita varios GB de memoria):

```
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-O1 -DCAMILO_BUILD_TESTS=ON -DCAMILO_SANITIZE=address,undefined,float-cast-overflow
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-O1 -DCAMILO_BUILD_TESTS=ON -DCAMILO_SANITIZE=thread
TSAN_OPTIONS=suppressions=Tests/tsan.supp ./build-tsan/CamiloAnalyzerTests
```

`Tests/tsan.supp` suprime únicamente un fallo interno de `juce::Thread` en JUCE 8.0.6 (marca el hilo como terminado antes de soltar su propio mutex); el proyecto no usa `juce::Thread`.

GitHub Actions ejecuta estas pruebas en un trabajo aparte (`analysis-tests`) en Linux, normales y con AddressSanitizer + UBSan, ThreadSanitizer y una pasada optimizada de tiempos (esta última es informativa). No dependen de Windows ni de REAPER.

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
6. Comprobar que no hay cortes de audio con tu tamaño de búfer habitual, sobre todo con 64 muestras.
7. Comprobar que, con NVDA cerrado, la etiqueta de estado y el aviso del cuadro de resultados aparecen, y que REAPER no se bloquea.
