#!/usr/bin/env python3
"""Guided hardware safety tests for the FlySky build (requires pyserial)."""

from __future__ import annotations

import argparse
from datetime import datetime
import glob
from pathlib import Path
import re
import sys
import time

import serial

ROOT = Path(__file__).resolve().parents[2]


class TestFailure(RuntimeError):
    pass


class Guide:
    def __init__(self, port: str):
        self.telemetry = {}
        self.last_line = ""
        self.frame = 0
        self.results = []
        self.current = "startup"
        self.report_dir = ROOT / ".pio" / "guided"
        self.report_dir.mkdir(parents=True, exist_ok=True)
        self.report = self.report_dir / f"report-{datetime.now():%Y%m%d-%H%M%S}.txt"
        self.port = serial.Serial(port, 115200, timeout=0.1)

    def log(self, text: str = "") -> None:
        print(text, flush=True)
        with self.report.open("a", encoding="utf-8") as output:
            output.write(text + "\n")

    def send(self, command: str) -> None:
        self.port.write(command.encode("ascii"))
        self.port.flush()

    def parse(self, line: str) -> bool:
        self.last_line = line
        if "C:" not in line:
            return False
        self.frame += 1
        patterns = {
            "state": r"C:([A-Z_]+)",
            "drive": r"OCR2A=\s*(\d+)",
            "steering": r"OCR2B=\s*(\d+)",
        }
        for key, pattern in patterns.items():
            match = re.search(pattern, line)
            if match:
                self.telemetry[key] = int(match.group(1)) if key != "state" else match.group(1)
        for key, pattern in {"a": r"A(\d)(\d) OCR2A=", "b": r"B(\d)(\d) OCR2B="}.items():
            match = re.search(pattern, line)
            if match:
                self.telemetry[key] = (int(match.group(1)), int(match.group(2)))
        return True

    def read_for(self, seconds: float) -> None:
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            line = self.port.readline().decode("utf-8", errors="replace").strip()
            if line:
                self.parse(line)

    def fresh(self) -> None:
        self.port.reset_input_buffer()
        self.telemetry = {}
        self.last_line = ""

    def wait(self, predicate, expected: str, timeout: float = 6.0, unsafe=None):
        deadline = time.monotonic() + timeout
        seen_frame = self.frame
        while time.monotonic() < deadline:
            self.read_for(0.1)
            if self.frame == seen_frame:
                continue
            seen_frame = self.frame
            if unsafe and unsafe(self.telemetry):
                raise TestFailure(f"unsafe telemetry while waiting for {expected}: {self.last_line}")
            if predicate(self.telemetry):
                return self.telemetry.copy()
        raise TestFailure(f"expected {expected}; last telemetry: {self.last_line}")

    def stationary(self, duration: float, allowed_states=None) -> None:
        deadline = time.monotonic() + duration
        start_frame = seen_frame = self.frame
        while time.monotonic() < deadline:
            self.read_for(0.1)
            if self.frame == seen_frame:
                continue
            seen_frame = self.frame
            if self.telemetry.get("drive") != 0:
                raise TestFailure(f"expected stationary wheels: {self.last_line}")
            if allowed_states and self.telemetry.get("state") not in allowed_states:
                raise TestFailure(f"unexpected state: {self.last_line}")
        if self.frame == start_frame or self.telemetry.get("drive") != 0:
            raise TestFailure(f"no fresh stationary telemetry: {self.last_line}")

    def instruction(self, text: str) -> None:
        self.log(f"\n>>> {text}")

    def action(self, text: str) -> None:
        self.instruction(text + " Pulsa Enter cuando lo hayas hecho.")
        input()
        self.fresh()

    def step(self, name: str) -> None:
        self.current = name
        self.log(f"\nTEST: {name}")

    def passed(self, detail: str = "") -> None:
        self.results.append((self.current, "PASS"))
        self.log(f"PASS {self.current} {detail}")

    def ask(self, question: str, expected_yes: bool) -> None:
        while True:
            answer = input(f"{question} [S/N] ").strip().upper()
            if answer in ("S", "N"):
                break
        self.log(f"{question} Expected {'S' if expected_yes else 'N'}; user answered {answer}")
        if (answer == "S") != expected_yes:
            raise TestFailure(
                f"unexpected answer in {self.current}: expected {'S' if expected_yes else 'N'}, got {answer}"
            )

    def wait_drive_zero(self) -> None:
        self.wait(lambda t: t.get("drive") == 0, "OCR2A=0", timeout=2.0)

    def wait_state(self, *states: str) -> None:
        self.wait(lambda t: t.get("state") in states, "/".join(states))

    def drive_movement(self, direction: str, pedal: bool = False) -> None:
        control = "Selecciona FWD en el coche y pisa el pedal" if pedal else (
            "Aplica throttle de adelante" if direction == "forward" else "Aplica throttle de atrás"
        )
        expected_pins = (1, 0) if direction == "forward" else (0, 1)
        self.instruction(f"{control}, manteniéndolo hasta que se detecte movimiento.")
        self.wait(
            lambda t: t.get("drive", 0) > 0 and t.get("a") == expected_pins,
            f"OCR2A>0 and A={expected_pins}", timeout=10,
            unsafe=lambda t: t.get("drive", 0) > 0 and t.get("a") != expected_pins,
        )
        self.instruction("Suelta el control AHORA y pulsa Enter inmediatamente.")
        input()
        self.wait_drive_zero()
        self.ask(f"¿Observaste movimiento {direction}?", True)

    def steering_movement(self, left: bool) -> None:
        self.instruction(f"Gira el volante a la {'izquierda' if left else 'derecha'} y mantenlo.")
        expected_pins = (0, 1) if left else (1, 0)
        self.wait(
            lambda t: t.get("steering", 0) not in (0, 13, 255) and t.get("b") == expected_pins,
            f"active steering and B={expected_pins}", timeout=10,
            unsafe=lambda t: t.get("steering", 0) not in (0, 13, 255) and t.get("b") != expected_pins,
        )
        self.instruction("Centra el volante AHORA y pulsa Enter inmediatamente.")
        input()
        self.wait(lambda t: t.get("steering") == 255, "steering disabled", timeout=2.0)
        self.ask(f"¿Observaste dirección a la {'izquierda' if left else 'derecha'}?", True)

    def abort(self, error: BaseException) -> None:
        acknowledged = False
        try:
            self.send("X")
            deadline = time.monotonic() + 1.0
            while time.monotonic() < deadline and not acknowledged:
                line = self.port.readline().decode("utf-8", errors="replace")
                acknowledged = "EMERGENCY STOP: outputs disabled; reset required" in line
        except Exception:
            acknowledged = False
        try:
            self.log(f"\nFAIL {self.current}: {error}")
            if acknowledged:
                self.log("ABORT CONFIRMED: emergency stop active; drive=0 and steering disabled until reset.")
            else:
                self.log("ABORT NOT CONFIRMED: CUT CAR POWER NOW.")
            self.results.append((self.current, "FAIL"))
            self.log(f"Report: {self.report}")
        except Exception as log_error:
            print(f"Abort logging failed: {log_error}", file=sys.stderr)
        try:
            self.port.close()
        except Exception:
            pass

    def finish(self) -> None:
        self.log(f"\n{len(self.results)} guided tests passed")
        self.log(f"Report: {self.report}")
        self.port.close()


def discover_port() -> str:
    ports = glob.glob("/dev/cu.usbserial-*")
    if len(ports) != 1:
        raise TestFailure(f"expected one USB serial device, found: {', '.join(ports) or 'none'}")
    return ports[0]


def run(guide: Guide) -> None:
    guide.log("MOSTERRAK guided hardware tests")
    guide.log("The car must be supported with ALL wheels off the ground.")
    guide.instruction("Ruedas levantadas, zona despejada, pedales sueltos, throttle centrado y TX APAGADA.")
    if input("Escribe LISTO para continuar: ").strip().upper() != "LISTO":
        raise TestFailure("safety confirmation rejected")

    guide.read_for(1.0)
    guide.fresh()
    guide.send("cts1236")
    guide.step("initial_wait_tx")
    guide.read_for(0.5)
    if guide.telemetry.get("state") != "WAIT_TX":
        guide.action(
            f"El Arduino está recibiendo señal ({guide.last_line}). Apaga la TX y confirma "
            "que el LED del receptor indica pérdida de enlace (parpadeo lento, no fijo)."
        )
    guide.wait_state("WAIT_TX")
    guide.stationary(0.3, {"WAIT_TX"})
    guide.passed()

    guide.step("arming_blocks_full_throttle")
    guide.action("Selecciona SW1=RC, pon throttle adelante a tope y enciende la TX.")
    guide.wait_state("ARM_RC")
    guide.stationary(1.0, {"ARM_RC"})
    guide.ask("¿Permanecen las ruedas de tracción detenidas?", True)
    guide.action("Centra el throttle para armar RC.")
    guide.wait_state("RC")
    guide.passed()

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
    guide.action("Selecciona SW1=RC y centra el throttle.")
    guide.wait_state("RC")
    guide.instruction("Aplica throttle de adelante y APAGA LA TX en cuanto observes movimiento.")
    guide.wait(
        lambda t: t.get("drive", 0) > 0 and t.get("a") == (1, 0),
        "forward drive before TX loss", timeout=10,
        unsafe=lambda t: t.get("drive", 0) > 0 and t.get("a") != (1, 0),
    )
    guide.instruction("Apaga la TX AHORA si no lo has hecho.")
    guide.wait_state("WAIT_TX")
    guide.wait(lambda t: t.get("steering") == 255, "steering disabled")
    guide.wait_drive_zero()
    guide.ask("¿Se ha detenido el coche al apagar la TX?", True)
    guide.passed()

    guide.step("recovery_kid_requires_rc")
    guide.action(
        "Con la TX apagada selecciona SW1=KID y FWD en el coche. Mantén pisado el pedal, "
        "enciende la TX y espera a que el receptor tenga enlace."
    )
    start = time.monotonic()
    while time.monotonic() - start < 2:
        guide.read_for(0.1)
        if guide.telemetry.get("state") == "KID" or guide.telemetry.get("drive") != 0:
            raise TestFailure(f"unsafe KID recovery: {guide.last_line}")
    if guide.telemetry.get("state") not in ("WAIT_TX", "ARM_RC"):
        raise TestFailure(f"expected WAIT_TX/ARM_RC after recovery: {guide.last_line}")
    guide.ask("¿Han permanecido las ruedas detenidas?", True)
    guide.action("Suelta el pedal, selecciona SW1=RC y centra el throttle.")
    guide.wait_state("RC")
    guide.action("Con los pedales sueltos, selecciona SW1=KID.")
    guide.wait_state("KID")
    guide.wait_drive_zero()
    guide.passed()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="Serial port; auto-detected when only one is present")
    args = parser.parse_args()
    guide = None
    try:
        guide = Guide(args.port or discover_port())
        run(guide)
        guide.finish()
        return 0
    except BaseException as error:
        if guide:
            guide.abort(error)
        else:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
