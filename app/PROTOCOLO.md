# Protocolo de la aplicación común, versión 1

Es independiente del Puente actual (puerto 47800): esta usa el **47810**, TCP para las conexiones y UDP para los anuncios.

**Identidad.** Cada equipo crea la primera vez una clave P-256 y un certificado firmado por él mismo. Lo identifica la huella SHA-256 del certificado, no el nombre ni la dirección. Se guarda en `puente-app` (`~/.config` o `%LOCALAPPDATA%`).

**Anuncios.** Cada 2 s, un JSON a la red local: `puente` (versión), `id` (8 bytes de la huella), `nombre`, `sistema` y `puerto`. Quien oye uno contesta con el suyo directamente a quien lo mandó, con `respuesta: true`: así basta con que el cortafuegos deje entrar en uno de los dos. No se comprueban: solo dicen a dónde llamar.

**Conexión.** TLS 1.3 con certificado en los dos lados. Mensajes: 1 byte de tipo, 4 de longitud (little endian) y los datos, 16 KB como mucho.

| Tipo | Sentido | Contenido |
|---|---|---|
| `H` | los dos | saludo en JSON: `version`, `nombre`, `sistema`, `puerto`; quien llama añade `quiere` (`emparejar` o `sesion`) y `papel` (`prestar` o `usar`: lo que hace él) |
| `E` | quien llama | compromiso: SHA-256("puente-compromiso" + su número) |
| `N` | los dos | número al azar de 32 bytes |
| `K` | los dos | el usuario confirma el código |
| `R` | llamado | sesión aceptada |
| `d` | presta → usa | sus monitores en JSON: `[{x, y, w, h}]`, el principal primero |
| `m`, `w` | presta → usa | ratón y rueda: dos enteros de 16 bits (120 por paso de rueda) |
| `b`, `k` | presta → usa | botón y tecla: código evdev de 16 bits y 1 byte (pulsar o soltar) |
| `t` | presta → usa | 1 byte: el teclado y el ratón pasan al otro (1) o vuelven (0) |
| `P`, `Q` | los dos | pulso cada segundo y su respuesta; 5 s sin nada y se corta |
| `X` | los dos | fin, con el motivo |

**Emparejar.** Llama `H E`, responde `H N`, y quien llamó enseña su `N`. El código son seis cifras de SHA-256("puente-codigo" + huella de quien llama + huella del llamado + su número + el otro). Si alguien se pone en medio, las huellas cambian y el código no coincide; como el compromiso va antes de conocer el otro número, solo tiene una posibilidad entre un millón por intento. No se guarda nada hasta que los **dos** usuarios confirman.

**Sesión.** Solo entre emparejados. Quien llama comprueba la huella antes de decir nada; el llamado pregunta al usuario, salvo que haya elegido no volver a preguntar. Solo hay una conexión a la vez.
Si se corta sin querer, quien llamó lo intenta durante 30 s y el llamado no vuelve a preguntar durante un minuto.

**Canales.** El vídeo de cada monitor va por su propia conexión, para que no frene a las demás. La abre quien llamó, con `H {version, quiere: "canal", tipo: "video", n}`; solo se acepta del equipo con el que hay sesión, y se contesta `R`. Luego: `v` (1 byte: imagen completa, y H.264 Annex B; hasta 8 MB) y `r` (quien presta pide una imagen completa). Si se corta, lo reabre quien lo abrió. El color, si el vídeo no lo dice, es BT.601 de rango limitado.
