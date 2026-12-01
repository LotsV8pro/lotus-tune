# Cambios de Android - 2.3.3

Novedades exclusivas de la APK. No se incluyen en los paquetes de escritorio.

- Se eliminan los widgets de pantalla de inicio: codigo Java, layouts, animaciones y drawables. Queda unicamente la notificacion.
- El receptor de la notificacion se declara sin metadata de widget, para que los seis botones funcionen.
- La notificacion muestra el estado de aleatorio y de bucle en sus etiquetas.
- El buzon de acciones se limpia al cambiar de contexto y las llamadas JNI a metodos eliminados desaparecen.
- Arranque en frio de 1,3 s y resolucion de cancion de 0,3 a 0,8 s.
- Memoria nativa reducida al limitar el cache de caratulas a 8 originales de 320 px.
- Discord, MPRIS y now-playing.json se omiten en el telefono.
- El cine muestra Cargando mientras el stream se resuelve y el artista queda centrado.
- Cambio de cancion independiente: nombre y audio primero; letra, historial y precarga despues.
- Los saltos rapidos ya no se pierden por un temporizador de 180 ms.
