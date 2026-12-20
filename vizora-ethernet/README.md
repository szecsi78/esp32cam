# Vízóra-kép mentése Etherneten

A PC egy JPEG-képet ment a helyi hálózaton elérhető kamera RTSP-videójából vagy HTTP-képvégpontjáról. A mentett képen ellenőrizhető a vízóra számsorának és mutatóinak élessége.

A PC-re Python 3 és a PATH-ból futtatható FFmpeg szükséges. Kösd a kamerát Etherneten a helyi hálózatra, a PC-ről pedig használd a kamera IP-címét és a gyártó által megadott végpontot. A pontos útvonal és az esetleges hitelesítés a kameramodelltől függ.

RTSP használata PowerShellben, példa útvonallal.

```powershell
$env:CAMERA_URL = 'rtsp://192.168.1.50:554/stream1'
python .\kepmentes.py --output .\vizora.jpg
```

HTTP-képvégpont használata, példa útvonallal.

```powershell
python .\kepmentes.py --url 'http://192.168.1.50/snapshot.jpg' --output .\vizora.jpg
```

Ha a kamera kamerafiókot kér, add meg a kamera dokumentációja szerinti hitelesített címet a `CAMERA_URL` környezeti változóban. A mentés csak sikeres képrögzítés után írja felül a célfájlt. Az óraállás automatikus felismerése külön lépés.

## ESP32-S3-ETH és OV5640

A firmware a W5500 vezérlőt használja. Az ESP DHCP-n kap IPv4-címet, a PC a JPEG-et HTTP-n tölti le. A lábkiosztás a Waveshare ESP32-S3-ETH gyártói példájából származik. A SpotPear feliratú panel fizikai egyezését a panelverzió alapján lehet ellenőrizni.

1. Áramtalanítva csatlakoztasd a kamerát. Az első próbánál adj USB-tápot, és kösd az RJ45 portot DHCP-t biztosító helyi hálózatra. PoE csak a megfelelő PoE-bővítővel használható.
2. Arduino IDE-ben nyisd meg a **firmware/vizora_eth/vizora_eth.ino** fájlt. Válaszd az Espressif **3.x** panelcsomagot és az **ESP32S3 Dev Module** panelt. Állítsd be a tényleges flashméretet, és 8 MB-os PSRAM esetén válaszd az **OPI PSRAM** lehetőséget. A soros monitor sebessége **115200 baud**.
3. Az **[ETH] Kep:** sorban kiírt címet nyisd meg a PC-n. A **/capture** JPEG-et ad. A gyökéroldalon közvetlenül ellenőrizhető a kamera képe.

~~~powershell
python .\kepmentes.py --url 'http://192.168.1.50/capture' --output .\vizora.jpg
~~~

A példabeli IP-címet cseréld a soros monitoron kiírtra. A felbontás működő PSRAM esetén 800 × 600, egyébként 320 × 240.

- [ESP32-S3-ETH gyártói dokumentáció és kapcsolási rajz](https://www.waveshare.com/wiki/ESP32-S3-ETH)
- [Gyártói mintaprojektek](https://files.waveshare.com/wiki/ESP32-S3-ETH/ESP32-S3-ETH-Demo.zip)
