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
