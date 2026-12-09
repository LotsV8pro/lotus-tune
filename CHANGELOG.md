# Historial de versiones

Lo que cambia en la version mas reciente. Los paquetes estan en
https://github.com/LotsV8pro/lotus-tune/releases.

## 2.3.10 (2026-12-09)

### Interfaz

- El dialogo "Novedades" muestra los cambios reales de esta version en el telefono y en el escritorio, en vez del enlace al changelog de GitHub.

## 2.3.9 (2026-12-09)

### Interfaz

- El dialogo "Novedades" muestra los cambios reales de la version, no un enlace al changelog de GitHub.
- Se corrige el estado de sesion tras actualizar: si no hay cookies.txt con SAPISID, la app muestra "Modo invitado" en vez de fingir que la sesion sigue activa.

### Rendimiento

- Windows: el tema ya no se recarga en bucle al escribir config.ini (el consumo de CPU del proceso bajo de mas de 300 s a ~7 s por minuto).

## 2.3.8 (2026-12-09)

### Interfaz

- El dialogo "Novedades" muestra los cambios reales de la version en
  el telefono, en vez de un enlace al changelog de GitHub.

## 2.3.7 (2026-12-09)

### Windows / escritorio

- La reproduccion se quedaba en "Cargando" y mpv terminaba con
  "unrecognized file format". El resolvedor usaba `yt-dlp` desde el PATH
  (no siempre disponible tras actualizar la instalacion) y pasaba
  `--extractor-args youtube:player_skip=configs`, que con el yt-dlp
  incluido aborta con "cannot access local variable 'new_player_ytcfg'".
- Ahora se usa la ruta absoluta del `yt-dlp.exe` que viene con la app y
  no se pasan cookies ni extractor-args al resolver de reproduccion.
  Las cookies siguen usandose en el catalogo para las llamadas con sesion.

## 2.3.6 (2026-12-08)

### Inicio de sesion y cookies

- Al iniciar sesion con Google, las cookies se aplicaban solo tras reiniciar: el sondeo comprobaba un flag de sesion rechazada antes de leer el archivo nuevo. Ahora detecta el SAPISID en `cookies.txt`, limpia el flag y valida la sesion en el mismo arranque.
- El inicio de sesion del telefono recoge las cookies de `accounts.google.com` y `www.google.com`, no solo de los dominios de YouTube, y guarda la sesion en cuanto aparece.
- Las listas y los "Me gusta" se cargan solos tras el login (`refreshLikedSet` no estaba expuesto a QML y lanzaba `TypeError`; ahora se llama a `syncLiked`).

### Reproduccion y notificacion

- Pausar manualmente y abrir otra app multimedia (TikTok, YouTube...) ya no reanuda la cancion al volver. Se distingue la pausa explicita de la que envia el propio servicio por perdida de foco.
- La notificacion tenia cuatro acciones en la vista compacta y se republicaba en cada busqueda/volumen: ahora tiene tres y solo se actualiza cuando cambia el estado visible. Desaparecen los errores de Dynamic Island en MIUI.
- Los botones del reproductor usan `MouseArea` (el `TapHandler` no respondia al tacto) y miden 44 dp en el telefono.

### Listas y "Me gusta"

- "Me gusta" ya no se limita a 100 canciones: las listas automaticas de YouTube Music se paginan con su token de continuacion (243 en la prueba; 1005 tras importar desde Spotify).
- Importar "Me gusta" desde Spotify funciona con `YourLibrary.json` del ZIP de Datos de la cuenta y con URIs `content://` del selector de archivos. Muestra barra de progreso y contador durante la importacion.
- Se corrige el texto de ayuda, que indicaba un `LikedSongs1.json` que no existe en esas exportaciones.

### Interfaz en el telefono

- Inicio: tarjetas de 110 px en tres columnas, sin texto muerto de busquedas y con menos espacios; la seccion "Recomendado para ti" se oculta por duplicada.
- Libreria: una sola fila de filtros, tres columnas reales y sin iconos de descarga sobre cada tarjeta.
- Vista de lista: caratula y botones compactos, titulos a dos lineas y acciones en menos filas.
- Escala de fuentes y cabeceras adaptadas; estilo Lotus y modo compacto por defecto en el telefono.

## 2.3.5 (2026-12-03)

### Letras

- Los proveedores de letra se inician escalonados en el telefono, en las dos rutas (con y sin cache). Antes se lanzaban los seis a la vez en el mismo fotograma.
- Cada inicio escalonado comprueba la generacion de la busqueda: al saltar de cancion rapido, los proveedores pendientes de la anterior ya no mezclan sus lineas.
- El ajuste manual del desfase usa pasos de 50 milisegundos, igual que el lector. Antes saltaba de 250 en 250 y la letra daba un salto visible.

### Inicio de sesion

- Si al iniciar sesion habia una consulta en curso, las listas y los "Me gusta" se descartaban y solo aparecian tras reiniciar. Ahora se reintentan al terminar la consulta, con un limite de tres intentos.
- Al cerrar sesion, las listas de la cuenta desaparecen en el momento, sin esperar a reiniciar.

### Reproduccion

- Si pausas la musica y abres otro contenido multimedia, la app no vuelve a reproducir al salir de el. Un cambio de foco de audio ya no anula una pausa explicita.
- Al abrir una lista, el calentamiento de las primeras canciones va en un fotograma posterior. En el telefono se calientan dos, no cuatro.

### Interfaz

- El aviso de reproduccion solo cruza JNI cuando el estado cambia de verdad: los cambios de estado por cancion llamaban al mismo metodo varias veces.
- Se elimino un manejador de estado vacio que no hacia trabajo.

### Android

- Notificacion con seis acciones: anterior, reproducir, siguiente, me gusta, aleatorio y bucle. El estado de aleatorio y bucle se ve en los propios botones, con un fondo suave.
- El boton de me gusta de la notificacion es interactivo y cambia su icono al tocarlo.
- El arranque en frio baja a unos 1,5 segundos y la memoria nativa a ~77 MB.
