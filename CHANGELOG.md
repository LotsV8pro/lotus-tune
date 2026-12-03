# Historial de versiones

Lo que cambia en la version mas reciente. Los paquetes estan en
https://github.com/LotsV8pro/lotus-tune/releases.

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
