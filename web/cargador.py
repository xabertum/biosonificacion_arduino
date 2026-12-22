"""Abre el monitor de la planta y permite cargar los sketches desde sus tarjetas.

Una página web no puede grabar el Arduino, así que este programa la sirve en
http://127.0.0.1:8765 y, cuando pulsas "Cargar en la placa", llama a arduino-cli.
En Windows se arranca con doble clic en "Abrir monitor.bat". Solo usa Python.

Solo atiende a este ordenador, solo carga las carpetas biosonificacion_vN de este
proyecto y solo en un Arduino UNO WiFi Rev2 (nunca en el ESP32).
"""
import json, os, re, secrets, shutil, signal, subprocess, sys, tempfile, threading, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.request import urlopen

PUERTO = 8765
FQBN = 'arduino:megaavr:uno2018'
MAX_COMPILAR, MAX_CARGAR = 420, 90      # segundos
WINDOWS = os.name == 'nt'
AQUI = Path(__file__).resolve().parent
TOKEN = secrets.token_urlsafe(24)       # impide que otra web abierta en el navegador use este programa
RECONECTA = ('El programador del Arduino no responde. Desenchufa el USB del Arduino (no el del ESP32), '
             'espera 5 segundos, enchúfalo y vuelve a cargar.')


class Fallo(Exception):
    """Error con un mensaje pensado para enseñarlo en la página."""


def carpeta_sketches():
    for c in (AQUI, AQUI.parent):       # en el portátil están al lado; en el repositorio, un nivel por encima
        if any(c.glob('biosonificacion_v*/biosonificacion_v*.ino')):
            return c
    return AQUI


def pagina():
    for nombre in ('monitor-planta.html', 'monitor.html'):
        if (AQUI / nombre).exists():
            return AQUI / nombre
    raise Fallo('No encuentro monitor-planta.html junto a cargador.py.')


def buscar_cli():
    local, programas = os.environ.get('LOCALAPPDATA', ''), os.environ.get('ProgramFiles', '')
    ide = r'Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe'
    candidatos = [os.environ.get('ARDUINO_CLI'), shutil.which('arduino-cli'),
                  AQUI / 'arduino-cli.exe',
                  Path(programas, 'Arduino CLI', 'arduino-cli.exe'), Path(local, 'Arduino CLI', 'arduino-cli.exe'),
                  Path(local, 'Programs', 'arduino-cli', 'arduino-cli.exe'), Path(local, 'arduino-cli', 'arduino-cli.exe'),
                  Path.home() / 'arduino-cli' / 'arduino-cli.exe', Path.home() / 'bin' / 'arduino-cli.exe',
                  Path(local, 'Programs', ide), Path(programas, ide)]
    for c in candidatos:
        if c and Path(c).is_file():
            return str(c)
    raise Fallo('No encuentro arduino-cli en este ordenador.')


class Carga:
    """La carga en curso, o la última. Solo puede haber una a la vez."""

    def __init__(self):
        self.cerrojo = threading.Lock()
        self.datos = {'v': None, 'fase': 'libre', 'mensaje': ''}
        self.registro = []

    def estado(self):
        with self.cerrojo:
            return {**self.datos, 'registro': ''.join(self.registro)[-6000:]}

    def poner(self, fase, mensaje):
        with self.cerrojo:
            self.datos.update(fase=fase, mensaje=mensaje)
        print(mensaje, flush=True)

    def empezar(self, v):
        with self.cerrojo:
            if self.datos['fase'] in ('compilando', 'cargando'):
                return False
            self.datos = {'v': v, 'fase': 'compilando', 'mensaje': f'Compilando la v{v}…'}
            self.registro = []
        threading.Thread(target=self._trabajar, args=(v,)).start()
        return True

    def _trabajar(self, v):
        try:
            self._cargar(v)
            self.poner('hecho', f'v{v} cargada en el Arduino.')
        except Fallo as e:
            self.poner('error', str(e))
        except Exception as e:
            self.poner('error', f'Error inesperado: {e}')

    def _cargar(self, v):
        carpeta = carpeta_sketches() / f'biosonificacion_v{v}'
        ino = carpeta / f'{carpeta.name}.ino'
        if not ino.is_file():
            raise Fallo(f'No encuentro la carpeta {carpeta.name} con su sketch.')
        if 'arduino_secrets.h' in ino.read_text(encoding='utf-8') and not (carpeta / 'arduino_secrets.h').is_file():
            raise Fallo(f'Falta arduino_secrets.h, con los datos de tu WiFi, en la carpeta {carpeta.name}.')
        cli = buscar_cli()
        puerto = self._puerto(cli)
        binarios = Path(tempfile.gettempdir()) / 'monitor-planta' / carpeta.name
        binarios.mkdir(parents=True, exist_ok=True)
        print(f'Compilando la v{v}…', flush=True)
        codigo, _ = self._ejecutar([cli, 'compile', '--fqbn', FQBN, '--build-path', str(binarios), str(carpeta)], MAX_COMPILAR)
        if codigo is None:
            raise Fallo('La compilación tarda demasiado y la he parado. La placa sigue como estaba.')
        if codigo:
            raise Fallo('El sketch no compila. La placa sigue como estaba.')
        self.poner('cargando', f'Cargando la v{v} en {puerto}. No desenchufes el Arduino…')
        codigo, salida = self._ejecutar([cli, 'upload', '--fqbn', FQBN, '-p', puerto, '--input-dir', str(binarios), str(carpeta)], MAX_CARGAR)
        if codigo is None:
            raise Fallo(RECONECTA)
        if codigo:
            if re.search(r'access is denied|acceso denegado|port busy|resource busy|permission denied', salida, re.I):
                raise Fallo(f'Otro programa está usando {puerto}. Cierra el monitor serie del Arduino IDE y otras pestañas del monitor.')
            raise Fallo(RECONECTA)

    def _puerto(self, cli):
        for formato in (['--json'], ['--format', 'json']):      # cambia según la versión de arduino-cli
            codigo, salida = self._ejecutar([cli, 'board', 'list', *formato], 40, guardar=False)
            try:
                datos = json.loads(salida[min(i for i in (salida.find('{'), salida.find('[')) if i >= 0):])
            except ValueError:
                continue
            lista = datos.get('detected_ports') or [] if isinstance(datos, dict) else datos
            puertos = [p['port']['address'] for p in lista
                       if any(b.get('fqbn') == FQBN for b in p.get('matching_boards') or [])]
            if len(puertos) > 1:
                raise Fallo('Hay más de un Arduino UNO WiFi Rev2 conectado. Deja solo el de la planta.')
            if puertos:
                return puertos[0]
            raise Fallo('No encuentro el Arduino UNO WiFi. Comprueba que está enchufado por USB.')
        raise Fallo('arduino-cli no ha podido buscar el Arduino.')

    def _ejecutar(self, orden, limite, guardar=True):
        """Devuelve (código, salida); el código es None si se ha pasado del límite de tiempo."""
        extra = {'creationflags': subprocess.CREATE_NO_WINDOW} if WINDOWS else {'start_new_session': True}
        p = subprocess.Popen(orden, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding='utf-8', errors='replace', **extra)
        salida = []

        def leer():
            for linea in p.stdout:
                salida.append(linea)
                if guardar:
                    with self.cerrojo:
                        self.registro.append(linea)
        lector = threading.Thread(target=leer, daemon=True)
        lector.start()
        try:
            codigo = p.wait(limite)
        except subprocess.TimeoutExpired:
            codigo = None                                       # para arduino-cli y el avrdude que ha abierto
            if WINDOWS:
                subprocess.run(['taskkill', '/PID', str(p.pid), '/T', '/F'], capture_output=True)
            else:
                os.killpg(p.pid, signal.SIGKILL)
            p.wait(10)
        lector.join(5)
        return codigo, ''.join(salida)


carga = Carga()


class Peticion(BaseHTTPRequestHandler):
    def _responder(self, codigo, cuerpo, tipo='application/json'):
        if not isinstance(cuerpo, bytes):
            cuerpo = json.dumps(cuerpo).encode()
        self.send_response(codigo)
        self.send_header('Content-Type', tipo + '; charset=utf-8')
        self.send_header('Content-Length', str(len(cuerpo)))
        self.send_header('Cache-Control', 'no-store')
        self.send_header('X-Frame-Options', 'DENY')
        self.end_headers()
        self.wfile.write(cuerpo)

    def _host_valido(self):
        return self.headers.get('Host') == f'127.0.0.1:{PUERTO}'

    def _autorizado(self):
        return self._host_valido() and secrets.compare_digest(self.headers.get('X-Monitor', ''), TOKEN)

    def do_GET(self):
        if not self._host_valido():
            self._responder(403, {'error': 'prohibido'})
        elif self.path == '/':
            try:
                html = pagina().read_text(encoding='utf-8')
            except Fallo as e:
                return self._responder(500, str(e).encode(), 'text/plain')
            marca = f'<script>window.CARGADOR={json.dumps(TOKEN)}</script></head>'
            self._responder(200, html.replace('</head>', marca, 1).encode(), 'text/html')
        elif self.path == '/hola':
            self._responder(200, {'programa': 'monitor-planta'})
        elif self.path == '/estado' and self._autorizado():
            self._responder(200, carga.estado())
        else:
            self._responder(404, {'error': 'no existe'})

    def do_POST(self):
        m = re.fullmatch(r'/cargar/([1-9]\d?)', self.path)
        if not self._autorizado():
            self._responder(403, {'error': 'Recarga la página y prueba otra vez.'})
        elif not m:
            self._responder(404, {'error': 'no existe'})
        elif carga.empezar(int(m[1])):
            self._responder(202, carga.estado())
        else:
            self._responder(409, {'error': 'Ya hay una carga en marcha.'})

    def log_message(self, *a):
        pass


class Servidor(ThreadingHTTPServer):
    allow_reuse_address = not WINDOWS       # en Windows dejaría abrir dos a la vez
    daemon_threads = True


def main():
    url = f'http://127.0.0.1:{PUERTO}/'
    try:
        servidor = Servidor(('127.0.0.1', PUERTO), Peticion)
    except OSError:
        try:
            abierto = json.load(urlopen(url + 'hola', timeout=3)).get('programa') == 'monitor-planta'
        except (OSError, ValueError):
            abierto = False
        if not abierto:
            sys.exit(f'Otro programa está usando el puerto {PUERTO}.')
        print('El monitor ya estaba abierto en otra ventana.')
        if '--sin-navegador' not in sys.argv:
            webbrowser.open(url)
        return
    print(f'Monitor de la planta en {url}\nDeja esta ventana abierta mientras lo usas. Para terminar, ciérrala.', flush=True)
    if '--sin-navegador' not in sys.argv:
        webbrowser.open(url)
    try:
        servidor.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
