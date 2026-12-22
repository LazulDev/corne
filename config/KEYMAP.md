# Keymap — Corne TP

La distribución sigue la del [Sofle](https://github.com/LazulDev/sofle) para poder alternar entre los dos teclados. Las teclas comunes ocupan la misma posición relativa. Lo que el Sofle tiene en teclas que el Corne no tiene se reparte entre capas y pulgares.

## Requisito previo en macOS

Configura la fuente de entrada como **Español ISO**, igual que en el Sofle. Con otra fuente, los símbolos y los acentos no coinciden con el diagrama.

## Diagrama

![Keymap](../assets/imgs/corne_tp.svg)

[keymap-drawer](https://github.com/caksoylar/keymap-drawer) lo genera al subir cambios a `main`. Las leyendas se configuran en `keymap_drawer.config.yaml`.

## Capas

| Capa | Cómo se abre | Contenido |
| --- | --- | --- |
| **WRITE** | Siempre activa | QWERTY español |
| **Symbols** | Pulgar izquierdo interior | Símbolos y flechas |
| **Numbers** | Pulgar derecho interior | Esc, números, Suprimir y F1 a F12 |
| **Config** | Los dos pulgares interiores a la vez | Bluetooth, volumen, multimedia, brillo, RESET y BOOT |

## Pulgares

| Posición | Pulsar | Mantener |
| --- | --- | --- |
| Izquierdo exterior | Control | Control |
| Izquierdo central | Cmd | Cmd |
| Izquierdo interior | — | Symbols |
| Derecho interior | — | Numbers |
| Derecho central | Espacio | — |
| Derecho exterior | Enter | Opción |

## Trackpad

| Gesto | Acción |
| --- | --- |
| Tocar con un dedo | Clic |
| Tocar con dos dedos | Clic derecho |
| Tocar y mantener | Arrastrar |
| Deslizar dos dedos | Desplazarse |
| Separar dos dedos | Ampliar (Cmd y +) |
| Juntar dos dedos | Reducir (Cmd y -) |

La sensibilidad del zoom se ajusta con `zoom-initial-distance` y `zoom-consecutive-distance` en `corne_tp_right.overlay`.

## Diferencias con el Sofle

| Función | Sofle | Corne |
| --- | --- | --- |
| Números y Esc | Fila superior | Numbers, en la fila superior y en las mismas columnas |
| Borrar | Encima de `'` | En el sitio de `'` |
| `'` y `?` | Junto a la P | La misma posición, dentro de Symbols |
| `@` y `#` | Opción + 2 y Opción + 3 | Symbols + N y Symbols + M |
| F1 a F12 | Symbols, fila de números | Numbers, fila central |
| Enter | Pulgar exterior | Pulgar derecho exterior, al pulsar |
| Control | Pulgar exterior izquierdo | Pulgar izquierdo exterior, en el sitio del Espacio izquierdo |
| Espacio | Un pulgar en cada mitad | Solo el pulgar derecho central |
| Opción | Un pulgar en cada mitad | Pulgar derecho exterior, al mantener |
| Suprimir | Pulgar exterior derecho | Numbers + Borrar |
| Volumen | Rueda | Config + Y, U e I |
| Config | Pulgar derecho interior | Los dos pulgares interiores |

Los símbolos de Shift + número, como `!`, `"`, `$`, `%`, `&`, `/`, `(`, `)` y `=`, se escriben con Numbers + Shift + número.
