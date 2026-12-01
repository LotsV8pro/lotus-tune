# Historial de versiones

Lo que cambia en la version mas reciente. Los paquetes estan en
https://github.com/LotsV8pro/lotus-tune/releases.

## 2.3.3 (2026-12-01)

### Cambio de cancion

Pasar de cancion deja de bloquear la interfaz. Lo que se ve y se oye va
 primero; el resto se reparte en tres momentos distintos.

- El nombre y la caratula se actualizan en el mismo instante del toque. El titulo se asigna antes de pedir el audio.
- La carga del stream ocurre aparte. Escribir el historial, guardar la sesion, buscar la letra y calentar las canciones siguientes ya no corre dentro del toque.
- Las escrituras de disco van en un paso posterior de 700 ms, lejos del cambio de pista.
- Se elimino el temporizador que retrasaba 180 ms la carga y descartaba los saltos rapidos. Cada toque cuenta.
- El trabajo pesado se agrupa: si saltas varias veces seguidas, solo se hace una vez para la cancion final.
- En el cine no hay desvanecimiento de la letra al cambiar de tema. Varias animaciones encadenadas hacian que la vista se quedara ralentizada.

### Letras

- Se separan las palabras pegadas que llegaban de los proveedores, entre ellas inaway, imaway e imnaway.
- La traduccion se coloca con la misma altura de linea que el texto cantado. Antes, en frases de dos lineas, caia encima del verso siguiente.
- El contorno va pegado a la letra iluminada. Un texto de halo independiente se desplazaba en las frases largas y se leia como letra duplicada.
- Los tiempos acumulados de escucha se conservan cuando una cancion vuelve a sonar. Antes volver a reproducirla borraba su tiempo.

### Navegacion e interfaz

- Cada artista de una colaboracion se puede tocar por separado en la cola, las tarjetas de inicio, el mini reproductor y la pantalla completa. Antes todo el nombre abria una sola pagina.
- Los nombres de artista se subrayan al pasar el raton en el mini reproductor, para que se vea que son interactivos.
- El artista queda centrado en la pantalla completa cuando el titulo esta centrado.
- Durante la carga, el cine muestra Cargando en lugar del reloj detenido en cero.
- La seccion Mas escuchado tiene su propia tarjeta, separada de Recomendado para ti. Es una radio a partir de la cancion mas escuchada, con una sola tarjeta compacta.
- Los nombres de las radios llevan un solo artista y subtitulos que explican el origen, no el titulo de la cancion de la que vienen.
- Las caratulas remotas se decodifican a 256 pixeles. El caché de originales baja de 24 a 8 fotos y de 544 a 320 pixeles.

### Modo invitado

Se puede buscar, reproducir, abrir radios y ver artistas sin iniciar sesion.

- Me gusta se oculta de la barra inferior y del rail lateral cuando no hay cuenta.
- Aparece una etiqueta discreta que indica el modo invitado, sin dialogos ni bloqueos.
- Discord, MPRIS y el archivo now-playing.json no se ejecutan en el telefono, donde no tienen consumidor.

### Android

- El receptor de acciones de la notificacion se declara de nuevo, sin metadata de widget. Sin el, los botones de la notificacion no llegaban a ningun sitio.
- Los widgets de inicio se eliminan por completo: Java, layouts, animaciones y drawables. Queda la notificacion con seis acciones, incluido el estado de aleatorio y de bucle.
- El buzón de acciones se limpia al cambiar de contexto, para que las resoluciones viejas no sigan consumiendo red.
- El reloj de la notificacion se corrige una vez por segundo desde C++.
- Las llamadas JNI a metodos que ya no existen se eliminaron.
- El arranque en frio baja de 6,1 s a 1,3 s al diferir la restauracion de la sesion.
- La resolucion de una cancion baja de 2,8 s a entre 0,3 y 0,8 s al no renovar el arranque en respuestas correctas sin formatos.

### Windows y Linux

- Las rutas anonimas de la API y el reproductor funcionan sin cuenta de Google.
- En escritorio se mantienen Discord, MPRIS y el archivo now-playing.json.
- La descarga local del stream evita el error loading failed que daba mpv con la URL firmada.
