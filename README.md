# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo con análisis en vivo, historial acumulado y pruebas automáticas

### Lectura directa con NVDA

El paquete incluye la biblioteca oficial NVDA Controller Client de NV Access. El plugin carga la DLL desde su propia carpeta VST3 y usa la API `nvdaController_testIfRunning`, `nvdaController_cancelSpeech` y `nvdaController_speakText` para enviar las lecturas directamente a NVDA. No depende de que NVDA pueda inspeccionar los controles gráficos del plugin.

- Cada lectura se muestra primero en el cuadro de resultados y se envía a NVDA unos 150 ms después, para que el anuncio del cambio de foco no la interrumpa.
- Las lecturas se envían desde un hilo propio, así que un NVDA lento o colgado no puede congelar la interfaz de REAPER. Si llegan varias lecturas seguidas, solo se dice la última, y antes de cada una se interrumpe lo que NVDA siga diciendo. Al cerrar la ventana, el plugin espera como máximo 1,5 s a ese hilo; si NVDA sigue colgado, lo deja terminar solo sin bloquear a REAPER.
- Una etiqueta de estado ("Estado de NVDA") indica si la última lectura llegó, y si no, por qué: NVDA cerrado, DLL ausente o lectura rechazada. En esos casos el aviso aparece también al principio del cuadro de resultados, que NVDA lee de forma nativa al recibir el foco.

Todos los atajos son `<modificadores>+<tecla>`. Por defecto los modificadores son `Ctrl+Alt` (con el Alt izquierdo: en Windows, la tecla Alt derecha se interpreta como AltGr y no cuenta como Ctrl+Alt). Si REAPER o el controlador de gráficos se quedan alguna combinación, en Ajustes se pueden cambiar todos a la vez por `Ctrl+Alt+Mayús` o `Ctrl+Mayús`. Los atajos funcionan desde cualquier pestaña. La lista completa vive en una sola tabla del código (`Shortcuts.cpp`) que alimenta a la vez el teclado y la pestaña Ayuda, así que no puede quedar desactualizada.

- **Lectura en vivo:** `R` resumen del análisis, `P` diez picos, `N` nota fundamental, `F` ir al campo de frecuencia.
- **Captura:** `Espacio` iniciar o detener (al detener se lee el informe), `H` informe, `J` picos, `B` borrar.
- **Cronología:** `Flecha izquierda` y `Flecha derecha` pulso anterior y siguiente; `Flecha arriba` y `Flecha abajo` compás anterior y siguiente; `Re Pág` y `Av Pág` porción anterior y siguiente; `T` releer la posición actual; `Inicio` y `Fin` primera y última; `G` ir al campo «Ir al compás».
- **Pestañas y ayuda:** `1` a `4` cambian de pestaña, `A` abre y lee la ayuda, `D` diagnóstico.
- **Voz y resultados:** `E` repite la última lectura, `S` calla la voz al instante, `M` alterna lecturas completas y concisas, `C` copia el resultado, `I` guarda el resultado en un archivo de texto y lo abre.

Con algunos controladores gráficos de Intel, `Ctrl+Alt+Flecha` puede girar la pantalla; si te pasa, cambia los modificadores en Ajustes.

Los atajos funcionan también con el foco en el cuadro de resultados o en el campo de frecuencia. Si REAPER se queda con alguna combinación antes de que llegue al plugin, activa en la ventana del efecto la opción de enviar todo el teclado al plugin; las acciones siguen disponibles con Tab y Enter en los botones.

El cuadro de resultados conserva el cursor de texto para que NVDA pueda recorrerlo; se puede seleccionar y copiar, pero no se puede modificar (ni con teclado ni desde el menú contextual).

### Interfaz

La ventana se organiza en tres zonas, de arriba abajo:

1. **Cabecera con la barra de estado.** Una línea que se actualiza sola: si llega audio, la frecuencia de muestreo, el tamaño de la FFT, si hay una captura activa y si NVDA recibe las lecturas.
2. **Cuatro pestañas** (botones en el orden de tabulación; con el foco en una pestaña, las flechas izquierda y derecha pasan a la anterior o la siguiente; también `1` a `4` con los modificadores). Al cambiar de pestaña, NVDA dice su nombre y posición, y el plugin recuerda la última pestaña usada.
   - **En vivo:** *Informes en vivo* (resumen completo, diez picos, nota fundamental) y *Consultas puntuales* (una banda concreta; el nivel en una frecuencia que escribes).
   - **Captura:** un único botón *Iniciar captura / Detener captura* con una línea que cuenta cuántas ventanas y posiciones lleva; *Resultados de la captura* (informe y picos); y *Cronología musical* con navegación por compás y por pulso, la posición actual y un campo *Ir al compás*.
   - **Ajustes:** cronología (resolución y ventana), lecturas y notas (completas o concisas, numeración de octavas), apariencia (tamaño del texto y contraste), modificadores de los atajos, voz (estado de NVDA y prueba) y diagnóstico (leer, copiar al portapapeles, mostrar el archivo de registro).
   - **Ayuda:** cómo trabajar con el plugin y todos los atajos, con los modificadores que estén elegidos.
3. **Resultado.** Un cuadro común, siempre visible, con la última lectura, y los botones *Repetir lectura*, *Callar voz*, *Copiar resultado* y *Guardar informe*.

Los controles de otras pestañas no existen para el teclado ni para el lector de pantalla mientras no estén visibles, así que Tab solo recorre lo que corresponde. La ventana es redimensionable (mínimo 880×740).

**Lecturas concisas.** En Ajustes, o con `M`, las lecturas pasan de informes completos a una frase corta con lo esencial ("La 3, 4 cents alta"; "Compás 5, pulso 2: 440,0 hercios, menos 12 decibelios (medios graves)."). Afecta al resumen en vivo, los diez picos, la nota fundamental y la cronología. `S` (o el botón *Callar voz*) silencia la voz de NVDA al instante y descarta lo que estuviera esperando su turno.

**Informes en archivo.** `I` (o *Guardar informe*) escribe el resultado en `Documentos\Camilo Spectrum Analyzer\Informes\informe-<fecha>.txt` (UTF-8 con marca de orden de bytes y finales de línea de Windows, para que el Bloc de notas muestre bien las tildes) y lo abre en el programa de texto de Windows, donde NVDA permite recorrerlo por palabras, líneas y búsqueda. Nunca sobrescribe un informe anterior.

**Apariencia.** Tamaño del texto (100, 125, 150 o 200 %), que agranda toda la ventana, y alto contraste (fondo negro, texto blanco y detalles amarillos). Una ventana más grande necesita más espacio en pantalla.

**Numeración de octavas.** Por defecto el Do central (MIDI 60, 261,63 Hz) se llama "Do 4", como en el estándar MIDI. Los teclados Yamaha lo llaman "Do 3"; hay un selector para elegir la convención.

Se guardan con el proyecto: la resolución y la ventana de la cronología, la última frecuencia consultada, la numeración de octavas, las lecturas concisas, los modificadores de los atajos, el tamaño del texto, el contraste y la última pestaña.

### Historial acumulado

Mientras la captura está activa, el hilo de audio acumula cada ventana espectral suavizada mediante sumas y máximos por bin. Si REAPER proporciona posición musical (PPQ y tempo), se registra además una cronología con compás, pulso y porcentaje dentro del pulso, con el pico de cada una de las seis bandas. Admite hasta 8192 posiciones.

- **Ventana de la cronología.** Un selector elige cuánto tiempo abarca cada lectura de la cronología (a 44,1 kHz):
  - *Detalle de frecuencia*: 743 ms y 1,35 Hz por paso (la misma ventana que el análisis en vivo). Separa bien las notas graves, pero cada lectura equivale a un pulso y medio a 120 BPM.
  - *Equilibrada* (por defecto): 186 ms y 5,4 Hz por paso; una lectura nueva cada 46 ms.
  - *Detalle temporal*: 93 ms y 10,8 Hz por paso; una lectura nueva cada 23 ms.

  Una ventana corta sigue mucho mejor los cambios dentro del pulso (en las pruebas, un tono que cambia a mitad de cada pulso se separa 113 veces mejor con la equilibrada que con la larga, que lo mezcla casi por completo), pero distingue peor las notas graves: con 5,4 o 10,8 Hz por paso, las notas por debajo de unos 100 Hz pueden confundirse entre sí. Cada posición guarda la duración de su ventana, y la posición registrada es el centro de esa ventana. Elegir resoluciones de 1 % o 5 % del pulso solo tiene sentido con las ventanas cortas.
- **Tres niveles de lectura.** Cada posición de la cronología es una *porción* (el detalle más fino). Un *pulso* y un *compás* agrupan sus porciones y se leen como resumen: el pico más fuerte de cada banda dentro del pulso o del compás (y, en el compás, en qué pulso suena). Las flechas izquierda y derecha recorren pulsos, arriba y abajo compases, Re Pág y Av Pág porciones, y «Ir al compás» salta a un compás y lee su resumen. Al llegar al primero o al último se avisa.
- **Número de compás.** El wrapper VST3 de JUCE no recibe el número de compás del host, así que se calcula a partir del PPQ suponiendo una métrica constante y que el compás 1 empieza en el PPQ 0. Los cambios de tempo no afectan, pero sí los cambios de compás y el desfase de inicio de proyecto de REAPER. Contrasta el compás con la regla de REAPER.
- El promedio es una media temporal de magnitudes espectrales, no una medición RMS. El máximo es un peak-hold por frecuencia y puede combinar instantes distintos.
- Borrar, iniciar y detener son seguros frente al hilo de audio: si un borrado coincide con una ventana en proceso, el hilo de audio repite el borrado en el siguiente bloque.
- Si REAPER vuelve a preparar el plugin con la misma frecuencia de muestreo, la captura se conserva; solo se descarta si cambia la frecuencia de muestreo.
- El historial vive en memoria; no se guarda en el proyecto.
- Si el host no comunica PPQ y tempo, la cronología musical no se registra; el historial acumulado sí.

### Análisis espectral

- **Tamaño de la FFT adaptado a la frecuencia de muestreo**, para mantener unos 1,4 Hz por bin: 4096 puntos a 8 kHz, 16384 a 22,05 y 32 kHz, 32768 a 44,1 y 48 kHz, 65536 a 88,2 y 96 kHz, 131072 a 176,4 y 192 kHz y 262144 a 384 kHz. Solapamiento del 75 %. Cambiar la frecuencia de muestreo descarta la captura en curso.
- Un solo cálculo de FFT para los dos canales (izquierdo como parte real y derecho como imaginaria).
- Ventana Hann sin normalizar (ganancia coherente 0,5). Los espectros se guardan como amplitudes de pico lineales: un seno de amplitud 1 da 0 dBFS con cualquier tamaño de FFT.
- Frecuencia del pico por interpolación parabólica en magnitudes logarítmicas; el nivel se corrige dividiendo por la respuesta exacta de la ventana Hann en el desplazamiento estimado. En las pruebas, el error de frecuencia es menor que 0,02 bins y el de nivel menor que 0,05 dB para tonos estables. Un Mi 1 (41,2 Hz) se estima con menos de 0,12 cents de error entre 88,2 y 192 kHz.
- Los picos de una banda son máximos locales: la falda o un lóbulo lateral de un pico de otra banda no se informa como pico. La lista de diez picos ignora lo que esté más de 45 dB por debajo del pico más fuerte, así que un tono puro da un solo pico.
- L y R se analizan por separado y se combinan por potencia. Una señal presente en un solo canal se lee unos 3 dB más baja.
- La frecuencia consultada se interpola entre bins; no es un pico.
- Suavizado exponencial corto entre ventanas en el análisis en vivo; las ventanas cortas de la cronología no se suavizan.

### Nota fundamental

Se buscan los picos que destacan claramente sobre el suelo de ruido y se prueban como fundamentales los submúltiplos de los picos más fuertes. Gana el candidato con más armónicos presentes, y su frecuencia se refina con esos armónicos. Funciona bien con una nota estable y aislada (también si falta la fundamental); no es un detector polifónico, y con acordes, percusión o ruido puede fallar o decir que no hay nota. Con ruido blanco o silencio no devuelve ninguna nota. El informe indica cuántos armónicos se encontraron y, si otra octava puntúa casi igual (por ejemplo, cuando la fundamental es más débil que el segundo armónico), avisa de que la octava es dudosa y cuál sería la alternativa, en lugar de equivocarse en silencio.

## Fiabilidad y rendimiento

- **Entrada inválida.** Las muestras NaN, infinitas o fuera de ±10 000 se sustituyen (a cero o al límite) solo en la copia que se analiza; el audio que atraviesa el plugin no se modifica nunca. El informe completo indica cuántas se sustituyeron, para localizar el plugin anterior que las produce.
- **Audio ausente.** Las lecturas en vivo avisan si el plugin aún no ha recibido audio o si lleva más de 1 s sin recibirlo (transporte parado, pista silenciada o bypass), porque entonces las cifras son las del último audio recibido.
- **Datos del host.** PPQ, tempo, compás y contador de compases se validan antes de usarse (NaN, infinitos, ceros, valores enormes); un host que envíe datos absurdos no puede provocar divisiones por cero ni conversiones fuera de rango.
- **Cronología sin lecturas rotas.** La lectura de la cronología desde la interfaz usa un seqlock con las barreras de memoria necesarias también en procesadores de orden débil.
- **Coste.** Cada ventana (cada 8192 muestras) hace una sola FFT compleja para los dos canales, y el historial se acumula sin bucles de comparación atómica. Medido en una compilación optimizada (`RelWithDebInfo`) en un contenedor de un solo núcleo, con la captura activa y la ventana equilibrada de la cronología: carga media de CPU de aproximadamente el 0,6 % (0,3 % antes de añadir la ventana corta de la cronología), y un pico de unos 0,77 ms en el bloque que contiene una ventana (antes de la FFT única para los dos canales, unos 1,4 ms). Eso equivale a un 7 % del tiempo disponible con búferes de 512 muestras y a cerca del 53 % con búferes de 64 muestras a 44,1 kHz. Son cifras de una máquina concreta: ejecuta `CamiloAnalyzerTests` compilado en `RelWithDebInfo` en tu equipo para ver las tuyas. Con búferes de 64 muestras y otros plugins pesados puede convenir mover el análisis a un hilo aparte; con 128 o más, no debería hacer falta.
- Hasta que se llena la ventana de la FFT (unos 0,74 s, con la FFT adaptada) no hay ninguna lectura.

## Diagnóstico y registro

El plugin escribe un registro de texto en `%APPDATA%\Camilo Spectrum Analyzer\diagnostico.log` (se conserva un máximo de unos 256 KB más una copia anterior; si no se puede escribir, no pasa nada). Anota: la configuración al preparar el plugin (frecuencia de muestreo, bloque, FFT, si se descartó el historial), abrir y cerrar el editor, los cambios de estado de NVDA, entradas con valores no válidos, datos de posición absurdos del host, y cuándo el audio deja de llegar o vuelve. Nunca se escribe desde el hilo de audio: un temporizador de la interfaz, cada 2 s, revisa los contadores.

`Ctrl+Alt+D` (o el botón "Diagnóstico") muestra y lee un informe con la versión, el programa anfitrión, la frecuencia de muestreo, el tamaño de bloque más reciente, la FFT, la ventana de la cronología, el audio recibido, si el host envía posición musical y tempo, los contadores de problemas, el estado de NVDA, la ruta del registro y sus últimas líneas. Si algo falla en tu equipo, adjunta ese texto o el archivo de registro.

## Pruebas automáticas

`Tests/AnalyzerTests.cpp` comprueba, sin host ni tarjeta de sonido:

- precisión de frecuencia y nivel (44,1, 48 y 96 kHz), canales izquierdo, derecho, mono y en oposición de fase, bandas y lóbulos laterales, lista de picos, consulta de frecuencia y nota fundamental (también con ruido y silencio);
- FFT adaptada a la frecuencia de muestreo (de 8 a 384 kHz), historial, borrado, `prepareToPlay`, estado guardado y cronología con una posición de REAPER simulada (4/4, 3/4 y 6/8), incluida la comparación de las tres ventanas con un tono que cambia a mitad de cada pulso;
- robustez: tamaños de bloque de 1 a 65 536 muestras (con el mismo resultado en todos), frecuencias de muestreo de 8 a 384 kHz, mono, NaN, infinitos, desnormales, silencio, saturación y catorce tipos de datos absurdos del host;
- aviso de audio ausente, servicio de voz (la última lectura gana, errores visibles, backend colgado), octava dudosa del detector de nota y registro de diagnóstico (rotación, escritura desde varios hilos, ubicación no escribible, informe del editor);
- concurrencia: el hilo de audio y la interfaz trabajando a la vez durante 90 s de audio simulado;
- interfaz: pestañas (por atajo, por botón y con las flechas), perfiles de modificadores (cada atajo de la tabla se ejecuta en cada perfil, y los demás perfiles no hacen nada), lecturas concisas, callar la voz, guardar informes (archivo, codificación, carpeta no escribible), apariencia y ajustes guardados, navegación por pulsos, compases y porciones, y además: tabla de atajos (todos se ejecutan, ninguno se repite, la ayuda los menciona), barra de estado y estado de la captura, navegación por la cronología (primera, última, anterior, siguiente, ir al compás), repetir y copiar, nombre y descripción de cada control para el lector de pantalla, textos con tildes, bloqueo de edición del cuadro de resultados y diseño: a cuatro tamaños de ventana y en cada pestaña, ningún control se sale, se solapa o queda sin sitio para su texto;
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

Las pruebas incluyen una regla que se aprendió por las malas: un `Processor` ocupa varios megabytes (los espectros compartidos con la interfaz están dimensionados para la FFT más grande), así que nunca debe crearse en la pila; los anfitriones lo crean en el montón.

## Compilación

Cada push a `main` inicia una compilación Windows x64 en un runner fijo (`windows-2022`). El CI comprueba que JUCE sea exactamente la versión 8.0.6 (por su commit), y las acciones de GitHub están fijadas por commit. GitHub Actions descarga la biblioteca oficial NVDA Controller Client (versión indicada en `NVDA_CONTROLLER_VERSION`), muestra su SHA256 en el registro, la incorpora al paquete VST3 y genera `Camilo-Spectrum-Analyzer-Windows-x64.zip`. Para fijar la descarga, copia el SHA256 del registro en `NVDA_CONTROLLER_SHA256`. Si la descarga falla, cambia `NVDA_CONTROLLER_VERSION` por una versión publicada de NVDA.

El plugin se enlaza con el runtime de Visual C++ de forma estática, así que no hace falta instalar el redistribuible de Visual C++ (el CI avisa si el binario todavía depende de esas DLL). Además del ZIP del plugin, el CI publica un segundo artefacto con los símbolos de depuración (`.pdb`), útil para analizar un cierre inesperado.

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
7. Comprobar con tu frecuencia de muestreo habitual (y, si puedes, con 96 kHz) que el plugin carga y lee bien, y que el log aparece en `%APPDATA%\Camilo Spectrum Analyzer`.
8. Probar la cronología con las tres ventanas sobre música con cambios dentro del pulso y decidir cuál prefieres como valor por defecto.
9. Comprobar que, con NVDA cerrado, la etiqueta de estado y el aviso del cuadro de resultados aparecen, y que REAPER no se bloquea.
