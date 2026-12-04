# Camilo Spectrum Analyzer

Analizador de espectro VST3 para Windows y REAPER, desarrollado con JUCE y compilado mediante GitHub Actions.

## Estado actual: prototipo 0.5 en validación

### Lectura directa con NVDA

El paquete incluye la biblioteca oficial NVDA Controller Client de NV Access. El plugin carga la DLL desde su propia carpeta VST3 y usa la API `nvdaController_testIfRunning` y `nvdaController_speakText` para enviar las lecturas directamente a NVDA. No depende de que NVDA pueda inspeccionar los controles gráficos del plugin.

Comandos cuando la ventana del plugin tiene el foco:

- `F1`: leer el pico dominante de graves (20–250 Hz).
- `F2`: leer el pico dominante de medios (250 Hz–4 kHz).
- `F3`: leer el pico dominante de agudos (4 kHz–Nyquist).
- `F4`: leer el informe completo.
- `F5`: leer la lista de los diez picos espectrales más destacados.
- `F6`: enfocar el campo de frecuencia personalizada. Escribe una frecuencia en hercios (por ejemplo, `1000`) y pulsa Enter para consultar su nivel estimado en dBFS.
- El botón «Consultar frecuencia» realiza la misma lectura. La consulta interpola la magnitud entre los bins vecinos de la FFT para la frecuencia solicitada; se basa en la última ventana de audio analizada y su precisión está limitada por la resolución espectral.
- `F7`: estimar la nota fundamental mediante análisis de la serie armónica. Lee la nota musical, frecuencia en Hz, desviación aproximada en cents y nivel estimado en dBFS. También hay un botón equivalente.
- `1` a `9`: leer individualmente las posiciones 1 a 9 de esa lista.
- `0`: leer la posición 10.

La lista se calcula a partir de máximos locales del espectro, se ordena por magnitud y exige una separación mínima de cuatro bins entre picos para evitar informar varias veces el mismo tono. Si la señal no contiene diez picos diferenciados, las posiciones restantes se anuncian como no disponibles.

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
2. Comprobar que F1–F6 y las teclas 1–0 llegan al plugin con la ventana enfocada y que el host no intercepta esas teclas.
3. Verificar con tonos de prueba la consulta de frecuencia personalizada y su interpolación.
4. Contrastar frecuencia y nivel con tonos de prueba conocidos en varias frecuencias de muestreo.
5. Medir el comportamiento con ruido, transitorios y señales estéreo fuera de fase.
