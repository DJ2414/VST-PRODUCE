# VST PRODUCE – EL TORO PRODUCE (versión base 0.1, sin compilar todavía)

## Instalar herramientas (Windows 10/11)
1. Visual Studio 2022 (Desarrollo de escritorio con C++), CMake y Git.
2. ONNX Runtime win-x64 (.zip): https://github.com/microsoft/onnxruntime/releases  (MIT)
3. Modelo htdemucs_6s.onnx (~258 MB, el de 32 bits): https://huggingface.co/StemSplitio/htdemucs-6s-onnx
   Cópialo en Documentos\ELTOROPRODUCE\

## Compilar
    cmake -B build -A x64 -DORT_DIR="C:/ruta/onnxruntime-win-x64-X.Y.Z"
    cmake --build build --config Release

Copia la carpeta "build/VstProduce_artefacts/Release/VST3/VST PRODUCE.vst3" (entera, con
onnxruntime.dll dentro) a C:\Program Files\Common Files\VST3 y re-escanea en FL Studio.

## Uso
Cargar Canción → Procesar → escuchar (clic en la onda: play/stop) → Exportar Pistas.
Modos: Voces+Instrumentos exporta Vocals e Instrumental; "Separar por Instrumento" exporta 6 pistas.
La perilla es paneo; el deslizador, volumen. Limpiar cancela; púlsalo otra vez para vaciar.

## Licencias (revisar antes de vender)
- JUCE: AGPLv3 o licencia comercial. ONNX Runtime: MIT.
- Demucs: código MIT; las fuentes difieren sobre el uso comercial de los pesos. Verifícalo.

## Pendiente
Compilar y probar; logo y acabados fieles a la imagen; iconos de instrumentos; indicador de nivel
por pista; barra de título y presets; guardar el estado en el proyecto del DAW; separar en
archivos modulares; tests; manual completo; GPU.
"Preservar Tonalidad" se omitió: el modelo no tiene un control real para eso.
