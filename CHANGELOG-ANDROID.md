# Cambios de Android - 2.3.5

Novedades exclusivas de la APK. No se incluyen en los paquetes de escritorio.

- Los seis proveedores de letra se escalonan (0/120/240/360/480/600 ms) en las dos rutas de busqueda, con guardia de generacion para no mezclar canciones al saltar rapido.
- El desfase manual usa pasos de 50 milisegundos.
- Login: reintento de listas y "Me gusta" cuando la consulta estaba ocupada; logout limpia las listas de la cuenta.
- Al abrir una lista solo se calientan dos canciones, en un fotograma posterior.
- Pausar la musica antes de abrir otra media no la reanuda al salir: un focus gain no anula la pausa explicita.
- Notificacion con seis acciones y estado de aleatorio/bucle en los botones, con fondo suave y corazon interactivo.
- Arranque en frio de ~1,5 s y memoria nativa de ~77 MB.
- Discord, MPRIS y now-playing.json no se ejecutan en el telefono.
