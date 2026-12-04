# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo con análisis en vivo e historial acumulado

### Lectura directa con NVDA

El paquete incluye la biblioteca oficial NVDA Controller Client de NV Access. El plugin carga la DLL desde su propia carpeta VST3 y usa la API `nvdaController_testIfRunning` y `nvdaController_speakText` para enviar las lecturas directamente a NVDA. No depende de que NVDA pueda inspeccionar los controles gráficos del plugin.

Comandos cuando la ventana del plugin tiene el foco:

- `Ctrl+Alt+R`: leer el resumen del análisis en vivo.
- `Ctrl+Alt+P`: leer los picos actuales.
- `Ctrl+Alt+N`: estimar la nota fundamental.
- `Ctrl+Alt+F`: enfocar el campo de frecuencia; escribe los hercios y pulsa Enter.
- `Ctrl+Alt+Espacio`: iniciar una captura nueva o detener la captura activa.
- `Ctrl+Alt+H`: leer el informe del historial.
- `Ctrl+Alt+Mayús+P`: leer los picos históricos.
- `Ctrl+Alt+T`: leer la posición musical seleccionada en la cronología.
- `Ctrl+Alt+Flecha izquierda/derecha`: recorrer las posiciones cronológicas anteriores o siguientes.
- `Ctrl+Alt+Suprimir`: borrar el historial.

Se retiraron los atajos F1–F12 y las teclas numéricas para evitar una asignación dispersa y reducir conflictos con REAPER. Las acciones menos frecuentes siguen disponibles mediante los controles agrupados de la interfaz.

La interfaz se organiza en cuatro bloques: análisis en vivo, frecuencia y afinación, captura e historial, y resultados. El bloque de historial permite elegir la resolución de la cronología musical: cada 10 %, 5 % o 1 % del pulso.

La lista en vivo se calcula a partir de máximos locales del espectro, se ordena por magnitud y exige una separación mínima de cuatro bins entre picos para evitar informar varias veces el mismo tono. Si la señal no contiene diez picos diferenciados, las posiciones restantes se anuncian como no disponibles.

### Historial acumulado

La captura se inicia y detiene con `Ctrl+Alt+Espacio`. Mientras está activa, el hilo de audio acumula cada ventana espectral suavizada mediante sumas y máximos por bin. Además, cuando REAPER proporciona posición musical, se registra una cronología con compás, pulso y porcentaje dentro del pulso. El porcentaje comienza en 0 % al inicio del pulso y llega hasta el último intervalo anterior al siguiente pulso; el comienzo del pulso siguiente vuelve a 0 %. En cada intervalo se conserva el pico máximo observado en cada una de las seis bandas: subgraves, graves, medios graves, medios, medios agudos y agudos. La cronología admite hasta 2048 posiciones y se puede recorrer con `Ctrl+Alt+Flecha izquierda/derecha`; `Ctrl+Alt+T` lee el punto seleccionado. El selector permite elegir intervalos de 10 %, 5 % o 1 % del pulso. La resolución efectiva también depende de la frecuencia de actualización de la FFT: elegir 1 % no crea por sí solo más muestras de audio ni garantiza que todos los intervalos tengan una lectura. Si el host no comunica PPQ y tempo, la cronología musical no se registra; el historial acumulado tradicional sigue funcionando. `Ctrl+Alt+H` informa el pico más fuerte del espectro promedio y el máximo observado por banda. `Ctrl+Alt+Mayús+P` consulta los picos locales del espectro de máximos. `Ctrl+Alt+Suprimir` borra la captura.

El promedio es una media temporal de magnitudes espectrales, no un promedio de presión sonora ni una medición RMS. El máximo es un historial tipo peak-hold por frecuencia: puede combinar máximos que ocurrieron en momentos diferentes y no representa necesariamente un único instante de la canción. El historial vive en memoria mientras la instancia del plugin permanece abierta; todavía no se guarda en un archivo ni se restaura al reabrir el proyecto. La captura registra audio siempre que el plugin reciba bloques de audio, por lo que conviene iniciarla justo antes de reproducir el fragmento que se desea estudiar y detenerla al terminar.

También hay botones equivalentes en la interfaz. NVDA debe estar abierto. Si la DLL falta o NVDA no responde, el plugin registra el problema en el log de JUCE; la lectura directa no se debe considerar validada hasta probarla en REAPER con NVDA.

### Análisis espectral

- FFT de 32768 muestras.
- Solapamiento del 75 %: nueva lectura de espectro cada 8192 muestras.
- Resolución nominal de aproximadamente 1,35 Hz por bin a 44,1 kHz y 1,46 Hz por bin a 48 kHz.
- Ventana Hann y estimación de frecuencia de pico mediante interpolación parabólica en magnitudes logarítmicas.
- Análisis independiente de los canales izquierdo y derecho; combinación por potencia para evitar cancelaciones de fase de una suma mono.
- Suavizado exponencial corto para estabilizar la lectura.
- Estimación de amplitud y nivel dBFS con corrección de ganancia coherente de la ventana Hann.

La resolución real depende de la frecuencia de muestreo del proyecto. A 44,1 kHz, la ventana de 32768 muestras abarca aproximadamente 743 ms y el salto entre análisis es de unos 186 ms. Hay un compromiso inevitable entre resolución en frecuencia y respuesta temporal.

## Interpretación y límites de precisión

El plugin informa el pico espectral más fuerte dentro de cada banda; no afirma que sea siempre la frecuencia fundamental de la nota o instrumento. La interpolación mejora la estimación de tonos estables, pero no elimina errores por ruido, transitorios, señales con varios parciales cercanos o baja relación señal/ruido. Los niveles dBFS son estimaciones de amplitud de pico y deben contrastarse con señales de referencia antes de usarse como medición calibrada.

El analizador combina las potencias de L y R para una lectura general. No ofrece todavía resultados independientes por canal, medición RMS ni ponderación perceptual. La detección de nota fundamental usa una estimación espectral por suma armónica: es útil sobre todo con una nota estable y aislada, pero no equivale a un detector polifónico y puede confundirse con acordes, percusión, ruido o transitorios.

## Compilación

Cada push a la rama `main` inicia una compilación Windows x64. GitHub Actions descarga la biblioteca oficial NVDA Controller Client, la incorpora al paquete VST3 y genera:

`Camilo-Spectrum-Analyzer-Windows-x64.zip`

Instalación: extrae el ZIP y copia la carpeta `Camilo Spectrum Analyzer.vst3` a:

`C:\Program Files\Common Files\VST3`

Después vuelve a escanear los plugins en REAPER. La DLL de NVDA se incluye dentro de la carpeta binaria del VST3; no requiere una instalación separada.

## Licencias

El proyecto utiliza JUCE 8.0.6, distribuido bajo AGPLv3 o licencia comercial. La biblioteca NVDA Controller Client se distribuye bajo LGPL 2.1. El paquete conserva el aviso de licencia de esa biblioteca cuando está presente en el archivo oficial. Revisa las condiciones de ambas licencias antes de redistribuir el plugin.

## Validación pendiente

1. Confirmar la lectura directa de NVDA dentro de REAPER.
2. Comprobar que F1–F12 y las teclas 1–0 llegan al plugin con la ventana enfocada y que el host no intercepta esas teclas.
3. Verificar con tonos de prueba la consulta de frecuencia personalizada y su interpolación.
4. Contrastar frecuencia y nivel con tonos de prueba conocidos en varias frecuencias de muestreo.
5. Validar promedio y peak-hold del historial frente a señales de prueba conocidas.
6. Medir el comportamiento con ruido, transitorios y señales estéreo fuera de fase.
