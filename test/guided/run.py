#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5,<4", "rich>=14,<16"]
# ///
"""Pruebas de banco guiadas para el firmware FlySky."""

from __future__ import annotations

import argparse
from datetime import datetime
import glob
from pathlib import Path
import re
import sys
import time

try:
    import serial
    from ui import Terminal
except ModuleNotFoundError as error:
    if error.name not in {"serial", "rich"}:
        raise
    raise SystemExit("Ejecuta «uv run --script test/guided/run.py» para cargar las dependencias.") from None

ROOT = Path(__file__).resolve().parents[2]
TELEMETRY = re.compile(
    r"^C:(?P<state>[A-Z_]+) +\| T:[^|]*A(?P<a>[01]{2}) OCR2A= *(?P<drive>\d+)"
    r" +\| S:[^|]*B(?P<b>[01]{2}) OCR2B= *(?P<steering>\d+)"
)

VR1_TELEMETRY = re.compile(r"\|\s*6:VR1\s+(?P<us>\d+)us \(\s*(?P<limit>\d+)\)")
VR1_RANGE = (115, 139)  # About 45–55% of the firmware's 0–254 scale
TESTS = {
    "initial_wait_tx": "Arranque con la emisora apagada",
    "arming_blocks_full_throttle": "Bloqueo de armado con el gatillo a fondo",
    "vr1_center": "VR1 a mitad de recorrido",
    "control_forward": "Tracción hacia delante",
    "control_reverse": "Tracción marcha atrás",
    "control_left": "Dirección a la izquierda",
    "control_right": "Dirección a la derecha",
    "kid_pedal_forward": "Pedal hacia delante en modo KID",
    "failsafe_tx_off": "Parada al apagar la emisora",
    "recovery_kid_requires_rc": "Recuperación de enlace con el pedal pisado",
}


class TestFailure(RuntimeError):
    pass


class Guide:
    def __init__(self, port: str, terminal: Terminal):
        self.telemetry = {}
        self.last_line = ""
        self.results: dict[str, str] = {}
        self.terminal = terminal
        self.port_name = port
        self.port = None
        self.current = "startup"
        self.report_dir = ROOT / ".pio" / "guided"
        self.report_dir.mkdir(parents=True, exist_ok=True)
        self.report = self.report_dir / f"report-{datetime.now():%Y%m%d-%H%M%S}.txt"

    def connect(self) -> None:
        self.port = serial.Serial(self.port_name, 115200, timeout=0.1)

    def log(self, text: str = "") -> None:
        with self.report.open("a", encoding="utf-8") as output:
            output.write(text + "\n")

    def send(self, command: str) -> None:
        self.port.write(command.encode("ascii"))
        self.port.flush()

    def read_frame(self) -> bool:
        raw = self.port.readline()
        if not raw.endswith(b"\n"):
            return False
        line = raw.decode("utf-8", errors="replace").strip()
        match = TELEMETRY.match(line)
        if not match:
            return False
        self.last_line = line
        vr1 = VR1_TELEMETRY.search(line)
        self.telemetry = {
            "state": match["state"],
            "drive": int(match["drive"]),
            "steering": int(match["steering"]),
            "a": tuple(map(int, match["a"])),
            "b": tuple(map(int, match["b"])),
            "vr1": int(vr1["limit"]) if vr1 else None,
            "vr1_us": int(vr1["us"]) if vr1 else None,
        }
        return True

    def fresh(self) -> None:
        self.port.reset_input_buffer()
        self.telemetry = {}
        self.last_line = ""

    def fail(self, message: str) -> None:
        last = self.last_line or "sin tramas completas"
        raise TestFailure(f"{message}\nÚltima telemetría · {last}")

    def wait(self, predicate, expected: str, timeout: float = 6.0, unsafe=None):
        deadline = time.monotonic() + timeout
        with self.terminal.waiting(f"Esperando {expected}…"):
            while time.monotonic() < deadline:
                if not self.read_frame():
                    continue
                if unsafe and unsafe(self.telemetry):
                    self.fail(f"Salida inesperada mientras se esperaba {expected}.")
                if predicate(self.telemetry):
                    return
        self.fail(f"Se agotó el tiempo de espera para {expected}.")

    def stationary(self, duration: float, allowed_states=None) -> None:
        deadline = time.monotonic() + duration
        last_frame = None
        with self.terminal.waiting("Comprobando que la tracción sigue a cero…"):
            while time.monotonic() < deadline:
                if self.read_frame():
                    last_frame = time.monotonic()
                    if self.telemetry["drive"] != 0:
                        self.fail("Se detectó tracción mientras las ruedas debían estar paradas.")
                    if allowed_states and self.telemetry["state"] not in allowed_states:
                        self.fail("El firmware salió del estado esperado.")
                if time.monotonic() - (last_frame or deadline - duration) > 0.3:
                    self.fail("Se interrumpió la telemetría durante la comprobación.")
        if last_frame is None:
            self.fail("No llegaron datos para comprobar la parada.")

    def center_vr1(self) -> str:
        self.instruction(
            "Coloca VR1 a mitad de recorrido con el gatillo centrado y los pedales sueltos. "
            "Deja VR1 ahí para las siguientes pruebas."
        )
        self.fresh()
        last_frame = time.monotonic()
        deadline = last_frame + 20
        centered_since = None
        with self.terminal.waiting("Buscando CH6 · objetivo 45–55 %") as status:
            while time.monotonic() < deadline:
                if not self.read_frame():
                    if time.monotonic() - last_frame > 0.5:
                        self.fail("Se interrumpió la telemetría mientras se comprobaba VR1.")
                    continue
                if self.telemetry["state"] != "RC" or self.telemetry["drive"] != 0:
                    self.fail("Para centrar VR1, el firmware debe seguir en RC con la tracción a cero.")
                now = time.monotonic()
                limit = self.telemetry["vr1"]
                centered = limit is not None and VR1_RANGE[0] <= limit <= VR1_RANGE[1]
                reading = "sin lectura CH6" if limit is None else f"{100 * limit / 254:.0f} %"
                self.terminal.update_vr1(status, reading, centered)
                if now - last_frame > 0.3:
                    centered_since = None
                last_frame = now
                if not centered:
                    centered_since = None
                elif centered_since is None:
                    centered_since = now
                elif now - centered_since >= 0.4:
                    return f"VR1 al {reading} · CH6 {self.telemetry['vr1_us']} µs"
        self.fail("VR1 no se mantuvo entre el 45 y el 55 %. Comprueba la rueda VR1 y la lectura de CH6.")

    def instruction(self, text: str) -> None:
        self.log(f"\n>>> {text}")
        self.terminal.instruction(text)

    def action(self, text: str) -> None:
        self.instruction(text)
        self.terminal.input("Pulsa Enter cuando esté listo")
        self.fresh()

    def step(self, name: str) -> None:
        self.current = name
        self.log(f"\nTEST: {name} · {TESTS[name]}")
        self.terminal.step(len(self.results) + 1, len(TESTS), TESTS[name])

    def passed(self, detail: str = "Verificado") -> None:
        self.results[self.current] = "PASS"
        self.log(f"PASS {self.current} · {detail}")
        self.terminal.passed(detail)

    def confirm(self, question: str) -> None:
        while True:
            answer = self.terminal.input(f"{question} (S/N)").strip().upper()
            if answer in ("S", "N"):
                break
        self.log(f"{question} Respuesta {answer}")
        if answer == "N":
            raise TestFailure("La observación en el coche no coincide con lo esperado.")

    def wait_drive_zero(self) -> None:
        self.wait(lambda t: t["drive"] == 0, "tracción a cero", timeout=2.0)

    def wait_state(self, *states: str) -> None:
        self.wait(lambda t: t["state"] in states, "estado " + " o ".join(states))

    def drive_movement(self, direction: str, pedal: bool = False) -> None:
        control = "Selecciona FWD en el coche y pisa el pedal" if pedal else (
            "Lleva el gatillo hacia delante" if direction == "forward" else "Lleva el gatillo hacia atrás"
        )
        movement = "hacia delante" if direction == "forward" else "hacia atrás"
        expected_pins = (1, 0) if direction == "forward" else (0, 1)
        self.instruction(f"{control}. Mantén la posición hasta el aviso de soltar.")
        self.wait(
            lambda t: t.get("drive", 0) > 0 and t.get("a") == expected_pins,
            f"tracción {movement}", timeout=10,
            unsafe=lambda t: t.get("drive", 0) > 0 and t.get("a") != expected_pins,
        )
        self.action("Suelta el control AHORA.")
        self.wait_drive_zero()
        self.confirm(f"¿Giraron las ruedas {movement}?")

    def steering_movement(self, left: bool) -> None:
        self.instruction(f"Gira el volante a la {'izquierda' if left else 'derecha'} y mantenlo.")
        expected_pins = (0, 1) if left else (1, 0)
        self.wait(
            lambda t: t.get("steering", 0) not in (0, 13, 255) and t.get("b") == expected_pins,
            "la respuesta de la dirección", timeout=10,
            unsafe=lambda t: t.get("steering", 0) not in (0, 13, 255) and t.get("b") != expected_pins,
        )
        self.action("Centra el volante AHORA.")
        self.wait(lambda t: t.get("steering") == 255 and t.get("b") == (1, 1), "dirección desactivada", timeout=2.0)
        self.confirm(f"¿Giraron las ruedas a la {'izquierda' if left else 'derecha'}?")

    def request_stop(self) -> bool:
        try:
            self.send("X")
            deadline = time.monotonic() + 1.0
            while time.monotonic() < deadline:
                line = self.port.readline().decode("utf-8", errors="replace")
                if "EMERGENCY STOP: outputs disabled; reset required" in line:
                    return True
        except Exception:
            pass
        return False

    def abort(self, error: BaseException) -> None:
        acknowledged = self.request_stop() if self.port is not None else None
        detail = str(error) or "Prueba interrumpida desde la terminal."
        self.results[self.current] = "FAIL"
        try:
            if acknowledged is not None:
                title = "Parada confirmada" if acknowledged else "CORTA LA CORRIENTE DEL COCHE AHORA"
                message = (
                    "El Arduino confirmó tracción a cero y dirección desactivada. "
                    "Reinicia el Arduino para continuar."
                    if acknowledged else "El Arduino no confirmó el comando de parada."
                )
                self.terminal.notice(title, message, "red")
                self.log(f"\n{title} · {message}")
            self.terminal.notice("Prueba interrumpida", detail, "red")
            self.log(f"\nFAIL {self.current} · {detail}")
            self.terminal.summary(TESTS, self.results, self.report)
        except Exception as log_error:
            print(f"{detail}\nNo se pudo completar el informe · {log_error}", file=sys.stderr)

    def finish(self) -> None:
        self.log(f"\n{len(self.results)} de {len(TESTS)} pruebas superadas")
        self.terminal.summary(TESTS, self.results, self.report)

    def close(self) -> None:
        if self.port is not None:
            self.port.close()


def discover_port() -> str:
    ports = glob.glob("/dev/cu.usbserial-*")
    if not ports:
        raise TestFailure(
            "El ordenador no detecta el Arduino por USB.\n\n"
            "1. Apaga el coche y desconecta el USB.\n"
            "2. Con el coche apagado, conecta el USB del Arduino al ordenador.\n"
            "3. Enciende el coche y vuelve a ejecutar el asistente.\n\n"
            "Si enciendes el coche antes de conectar el USB, el puerto /dev/cu.* no aparece."
        )
    if len(ports) != 1:
        raise TestFailure(f"Hay varios adaptadores USB. Indica el puerto con --port.\n{', '.join(ports)}")
    return ports[0]


def run(guide: Guide) -> None:
    guide.terminal.start(guide.port_name)
    guide.log(f"MOSTERRAK · Pruebas de banco · {guide.port_name}")
    if guide.terminal.input("Escribe LISTO para empezar").strip().upper() != "LISTO":
        raise TestFailure("Falta la confirmación de seguridad para iniciar las pruebas.")
    guide.connect()

    time.sleep(1.0)
    guide.fresh()
    guide.send("cts1236")
    guide.step("initial_wait_tx")
    guide.wait(lambda _: True, "telemetría del Arduino", timeout=1.0)
    if guide.telemetry.get("state") != "WAIT_TX":
        guide.action(
            "Apaga la emisora y comprueba que el LED del receptor parpadea despacio. "
            "El Arduino todavía indica enlace."
        )
    guide.wait_state("WAIT_TX")
    guide.stationary(0.3, {"WAIT_TX"})
    guide.passed()

    guide.step("arming_blocks_full_throttle")
    guide.action("Selecciona RC en SW1, lleva el gatillo hacia delante a fondo y enciende la emisora.")
    guide.wait_state("ARM_RC")
    guide.stationary(1.0, {"ARM_RC"})
    guide.confirm("¿Se quedaron paradas las ruedas de tracción?")
    guide.action("Centra el gatillo para armar RC.")
    guide.wait_state("RC")
    guide.passed()

    guide.step("vr1_center")
    guide.passed(guide.center_vr1())

    guide.step("control_forward")
    guide.drive_movement("forward")
    guide.passed()

    guide.step("control_reverse")
    guide.drive_movement("reverse")
    guide.passed()

    guide.step("control_left")
    guide.steering_movement(left=True)
    guide.passed()

    guide.step("control_right")
    guide.steering_movement(left=False)
    guide.passed()

    guide.step("kid_pedal_forward")
    guide.action("Deja los pedales sueltos y selecciona SW1=KID.")
    guide.wait_state("KID")
    guide.drive_movement("forward", pedal=True)
    guide.passed()

    guide.step("failsafe_tx_off")
    guide.action("Selecciona RC en SW1 y centra el gatillo.")
    guide.wait_state("RC")
    guide.instruction("Lleva el gatillo hacia delante y mantenlo hasta el aviso de apagar la emisora.")
    guide.wait(
        lambda t: t.get("drive", 0) > 0 and t.get("a") == (1, 0),
        "tracción antes de cortar el enlace", timeout=10,
        unsafe=lambda t: t.get("drive", 0) > 0 and t.get("a") != (1, 0),
    )
    guide.instruction("Apaga la emisora AHORA.")
    guide.wait_state("WAIT_TX")
    guide.wait(lambda t: t.get("steering") == 255 and t.get("b") == (1, 1), "dirección desactivada")
    guide.wait_drive_zero()
    guide.confirm("¿Se pararon las ruedas al apagar la emisora?")
    guide.passed()

    guide.step("recovery_kid_requires_rc")
    guide.action(
        "Con la emisora apagada, selecciona KID en SW1 y FWD en el coche. Mantén pisado "
        "el pedal, enciende la emisora y espera a que el receptor tenga enlace."
    )
    guide.stationary(2.0, {"WAIT_TX", "ARM_RC"})
    guide.confirm("¿Se quedaron paradas las ruedas?")
    guide.action("Suelta el pedal, selecciona RC en SW1 y centra el gatillo.")
    guide.wait_state("RC")
    guide.action("Con los pedales sueltos, selecciona SW1=KID.")
    guide.wait_state("KID")
    guide.wait_drive_zero()
    guide.passed()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="Puerto serie. Se detecta si hay un solo adaptador USB.")
    args = parser.parse_args()
    guide = None
    terminal = Terminal()
    try:
        guide = Guide(args.port or discover_port(), terminal)
        run(guide)
        guide.finish()
        return 0
    except (Exception, KeyboardInterrupt) as error:
        if guide:
            guide.abort(error)
        else:
            terminal.notice("No se pudo iniciar", str(error), "red")
        return 1
    finally:
        if guide:
            guide.close()


if __name__ == "__main__":
    sys.exit(main())
