# Third-party notices

## Bluetooth-Devices

The advertisements in `test_real()`, `test_mi()` and `test_qingping()` of `test/host/test_ble_adv.c` come from the tests of https://github.com/Bluetooth-Devices/xiaomi-ble (Apache License 2.0), https://github.com/Bluetooth-Devices/bthome-ble, https://github.com/Bluetooth-Devices/atc-ble and https://github.com/Bluetooth-Devices/qingping-ble (MIT license). Most were sent by real devices. The numbers of Xiaomi's and Qingping's models, what each kind of message means, and how the baby thermometer's two readings make a body temperature are in `components/nb_ble/src/ble_adv.c` as xiaomi-ble and qingping-ble have them. The code is this project's own. The encrypted packets in `test_sealed()` and how they are opened are from the same places.

## PiotrMachowski/Xiaomi-cloud-tokens-extractor

How Xiaomi's cloud signs somebody in by a code and is asked for keys, in `components/nb_bridge/src/mi_cloud.c` and `nb_mi_cloud.c`, follows https://github.com/PiotrMachowski/Xiaomi-cloud-tokens-extractor (MIT license) and xiaomi-ble's `cloud.py`. The code is this project's own; the known answers in `test/host/test_mi_cloud.c` were made with xiaomi-ble.

## NicoIIT/ha-ble-adv

The encodings of the LampSmart Pro lamps in `components/nb_ble/src/lamp_codec.c` are ported from `custom_components/ble_adv/codecs/` of https://github.com/NicoIIT/ha-ble-adv, and the frames in `test/host/test_lamp.c` come from its `tests/codecs/`. The timing of what the bridge sends follows the same project.

```
MIT License

Copyright (c) 2019 - 2025  @NicoIIT

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Koenkk/zigbee-herdsman-converters

What the data points of Tuya's `TS0601` devices mean, in `components/nb_zigbee/src/zb_ts0601.inc` and so in the firmware of the Bridge Pro, is taken from the definitions in https://github.com/Koenkk/zigbee-herdsman-converters 26.146.0 by `tools/gen_tuya_devices.py`; what can be set on Tuya's other devices (`zb_tuya.c`) was checked against them.

```
MIT License

Copyright (c) 2018 Koen Kanters

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## esptool-js

The web installer (`tools/build_installer.py`) carries `bundle.js` of https://github.com/espressif/esptool-js 0.7.1 unchanged, under the Apache License 2.0; the license is beside it as `LICENSE`. It isn't in this repository, nor in the firmware. In it are two more libraries:

**pako 2.1.0** (https://github.com/nodeca/pako), under the MIT license, and its parts from zlib under zlib's:

```
(The MIT License)

Copyright (C) 2014-2017 by Vitaly Puzrin and Andrei Tuputcyn

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

```
(C) 1995-2013 Jean-loup Gailly and Mark Adler
(C) 2014-2017 Vitaly Puzrin and Andrey Tupitsin

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
  claim that you wrote the original software. If you use this software
  in a product, an acknowledgment in the product documentation would be
  appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
  misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

**atob-lite 2.0.0** (https://github.com/hughsk/atob-lite), whose license names no owner:

```
This software is released under the MIT license:

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## The project's website

**Zen Antique** (https://github.com/googlefonts/zen-antique), Copyright 2021 The Zen Antique Project Authors, SIL Open Font License 1.1: `site/assets/font/title.woff2` has the characters of the headlines only. The licence is beside it, in `site/assets/font/OFL.txt`. Neither the firmware nor the web installer contains it.
