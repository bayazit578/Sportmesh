# Sportmesh

<img src="docs/logo.png" alt="logo" width="400"/>

## Описание проекта
Cистема КП для спортивного ориентирования, трейлов с возможностью мониторинга участников соревнований в реальном времени на основе кастомной mesh-сети

![scheme](img/scheme.jpg)

## Прошивка

Прошивка использует `Arduino`-фреймворк а преимущества лежащего под ней
фреймворка `esp-idf` (например задачи, очереди и семафоры из `FreeRTOS`)

### Зависимости

| Библиотека | Версия |
| --- | --- |
| [LoRaMesher][loramesher] | `1.0.0` |
| [RadioLib][radiolib] | `7.8.1` |
| [MFRC522][mfrc522] | `1.4.12` |
| [TM16xx LEDs and Buttons][tm16xx] | `0.7.2512` |

[loramesher]: https://github.com/LoRaMesher/LoRaMesher
[radiolib]: https://github.com/jgromes/RadioLib
[mfrc522]: https://github.com/miguelbalboa/rfid
[tm16xx]: https://github.com/maxint-rd/TM16xx

### Сборка

`debug`-конфигурация:
```shell
pio run -e debug
```

`release`-конфигурация:
```shell
pio run -e release
```

### Документация

Установите Doxygen и выполните:

```shell
doxygen Doxyfile
xdg-open docs/html/index.html
```

## Печатная плата

Проект KiCAD находится в `./sportmesh_pcb/`. В `./sportmesh_pcb/libs/` находится локальная библиотека
компонентов `easyeda2kicad`, созданная с помощью [easyeda2kicad.py](https://github.com/uPesy/easyeda2kicad.py).

В силу особенностей производства плата практически полностью разведена на одной стороне.
Вторая сторона используется в качестве земляного полигона.

### Эспорт для производства

Контуры платы вырезались на лазерном ЧПУ станке MiniMaker 2.

Для экспорта в векторный формат отверстий вместе с via можно использовать 
[gerbv](https://github.com/gerbv/gerbv), т.к. KiCAD не умеет экспортировать via
вместе с отверстиями в PDF.
Для этого экспортируйте NPTH+PTH+via в `drill` формат, а границу (`edge.cuts`) в `gerber`, а затем
откройте из в `gerbv` и сохраните в `.pdf/.svg`:
```shell
gerbv -x pdf -o holes.pdf board-cuts.gbr board.drl

