# Android Auto en el DM642

## Variantes

El build estándar solicita 800×480 a 30 fps. El build de prueba `python tools/build.py --hd` es exclusivo del C1A de 2.363.004 bytes. Solicita 1280×720 a 30 fps, margen inferior de 240 y 180 DPI. El DSP decodifica el cuadro completo para mantener las referencias. Convierte y envía a VRAM las primeras 480 filas. La imagen del teléfono debe respetar el margen superior cero.

El modo HD exige Baseline progresivo, CAVLC, una referencia como máximo, sin recorte SPS ni grupos de slices. Los límites de la cabecera se verifican antes de enviarla al CIC. Un formato HD incompatible deja la marca temporal `/dev/shmem/aap.sd-only` para la siguiente conexión. También se solicita SD al detectar un error fatal del decodificador en la ruta Layer Manager o dos ventanas seguidas con p95 de al menos 100 ms y 30 muestras por ventana. Las muestras requieren logging. No se fuerza el reinicio del CIC ni se renegocia en mitad de la sesión.

El binario HD amplía el registro externo persistente 4 de IALG en 3,5 MiB. La reserva se solicita al crear el decodificador incluso si el teléfono negocia SD después. Si el propio gestor de memoria rechaza la creación, la marca temporal no libera esa reserva. Para volver a la asignación original se necesita el paquete SD independiente. No promover la variante HD hasta verificar en hardware disponibilidad de memoria, primera imagen, estabilidad y recuperación del audio.

## Validación reproducible

Desde la raíz del worktree, con gcc, Python y FFmpeg con libx264 (variable FFMPEG si hace falta), y el mismo árbol libavc e67b0aa utilizado por el build TI.

```powershell
python tools/aavc_host/build_host.py --c64x --out out/host/aavc_host.exe
python tools/aavc_host/build_host.py --test --out out/kernels/aavc_host.exe
python tools/aavc_host/check_baseline.py out/host/aavc_dsp_host.exe
python tools/build.py --hd --out out/hd
python tools/build.py --out out/sd
python tools/aavc_host/check_pipeline.py $env:DSPIMG out/hd/build/aargb.bin
python tools/aavc_host/check_pipeline.py $env:DSPIMG out/sd/build/aargb.bin
```

DSPIMG debe apuntar a la imagen C1A original. La prueba de ida y vuelta opera en RAM. Los paquetes privados generados con certificado incluyen la clave local y deben permanecer fuera de las publicaciones.

El test de Baseline contrasta el YUV de 45 imágenes por caso con FFmpeg con el filtro de desbloqueo desactivado en ambos decodificadores. Comprueba 800×480, 1280×720 con 1, 2 y 4 slices, rechazo de dos referencias y fallo controlado sin segunda reserva. Los intrínsecos C64x se emulan en PC. El mapa TI acredita el enlace, no el tiempo de ejecución.

## Una prueba integrada en coche parado

1. Activar logging antes de conectar. Verificar en pantalla bordes, texto, barra de controles, ausencia de deformación y que la primera imagen aparece sin otra acción.
2. En un mapa con movimiento continuo, realizar giros rápidos, selección y vuelta atrás. Comprobar la última imagen tras detener el movimiento. Mantener proyección 30 minutos, alternando vídeo dinámico y pantalla fija.
3. Probar música, voz, indicaciones, menú BMW, PDC y cámara. Verificar vuelta a AA, desconexión, recuperación de HDD y reconexión. Recoger los logs antes de apagar.
4. Ejecutar `python tools/aavc_host/video_metrics.py CARPETA_LOGS` en PC. Comprobar el perfil y las dimensiones en AA SPS y que aparece AARG HD bank con dirección válida. En LR perf, comparar decoded, sentVRAM y presented por ventana. Los fps de una pantalla estática no miden la capacidad máxima.
5. Objetivos de p95 de 10 ms entre encolado de entrada y envío, 66 ms desde recepción en el adaptador hasta UpdateVfb, y 120 ms entre acción física y cambio visible. El segundo se registra en intervalos de 5 ms, con última categoría desde 250 ms. El tercero requiere vídeo externo. Rechazar si hay bloqueos, reinicios, deterioro del audio o retraso creciente.

El contador de llamadas puede superar al de imágenes. La versión 5 del estado mantiene los índices anteriores y añade en 42–45 el pico externo, errores de libavc, marca de recepción de la imagen transferida y cuadros decodificados de la sesión. La marca AAU1 precede a cuadros multislice y, con logging, también a los de una sola slice. El tiempo es monotónico en microsegundos módulo 2^32.


## Optimización C64x y lectura de los tiempos

La versión 5 conserva los índices de la versión 4. Las palabras 46 y 47 añaden el coste del último intercambio de L2 en microsegundos y el número acumulado de NAL de metadatos omitidas en el decodificador. En `LR DSP`, `decode_us` incluye el intercambio, la preparación de entrada y el trabajo PCI solapado durante el decode. Evitar sumar directamente `l2_us` o `transfer_us` a ese valor. La media comienza otra ventana cada 150 imágenes, con reloj supuesto de 600 MHz. La restauración de la memoria compartida con el decodificador nativo sigue activa.

En el banco de PC, la secuencia HD de 150 imágenes con un SEI por imagen hizo 150 entradas y omitió 150 SEI. Las dos capturas de teléfono 800×480 no tenían esos SEI por imagen. La secuencia limpia de 1.384 cuadros coincide con FFmpeg con el filtro desactivado. La segunda conserva un error de fin de datos 0x26e. La prueba HD de 900 imágenes con dos slices terminó sin errores.

En 720p el máximo local medido pasó de 3.587.584 a 3.230.720 bytes. El banco externo mantiene dos superficies acolchadas, 3.225.600 bytes usados de 3.670.016 reservados. El mapa de enlace ocupa 45.152 de 46.944 bytes del área L2. Los datos de escritorio comprueban resultados y tamaños. Faltan disponibilidad del banco externo, FPS, latencia y estabilidad en el CIC.
