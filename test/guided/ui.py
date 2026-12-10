"""Terminal presentation for the guided bench test."""

from pathlib import Path

from rich import box
from rich.console import Console, Group
from rich.padding import Padding
from rich.panel import Panel
from rich.progress_bar import ProgressBar
from rich.status import Status
from rich.table import Table
from rich.text import Text


class Terminal:
    def __init__(self) -> None:
        self.console = Console(highlight=False, markup=False)

    def start(self, port: str) -> None:
        self.console.print(Panel(
            Group(
                Text("Pruebas de banco", style="bold"),
                Text(f"FlySky FS-R11P  ·  {port}", style="dim"),
            ),
            title="MOSTERRAK",
            title_align="left",
            border_style="bright_cyan",
            box=box.ROUNDED,
            width=min(self.console.width, 72),
        ))
        self.notice(
            "Antes de empezar",
            "Levanta todas las ruedas y despeja la zona. Deja los pedales sueltos, "
            "el gatillo centrado y la emisora apagada.",
            "yellow",
        )

    def notice(self, title: str, message: str, color: str) -> None:
        self.console.print(Panel(
            Text(message), title=title, title_align="left", border_style=color,
            box=box.ROUNDED, width=min(self.console.width, 72),
        ))

    def step(self, index: int, total: int, title: str) -> None:
        heading = Text.assemble((f" {index:02d}/{total:02d} ", "bold black on bright_cyan"), "  ", (title, "bold"))
        self.console.print()
        self.console.print(heading)

    def instruction(self, message: str) -> None:
        text = Text.assemble(("›  ", "bright_cyan"), message)
        text.highlight_words(["AHORA"], "bold yellow")
        self.console.print(Padding(text, (0, 0, 0, 2)))

    def input(self, message: str) -> str:
        return self.console.input(Text.assemble(("  ↳  ", "bright_cyan"), (message + "  ", "bold")))

    def waiting(self, message: str) -> Status:
        return self.console.status(
            Text.assemble(" ", (message, "cyan")), spinner="dots", spinner_style="bright_cyan",
        )

    def update_vr1(self, status: Status, reading: str, centered: bool) -> None:
        status.update(Text.assemble(
            ("  VR1  ", "bold"), (reading, "bold green" if centered else "yellow"),
            ("  ·  objetivo 45–55 %", "dim"),
        ))

    def passed(self, message: str) -> None:
        self.console.print(Text.assemble(("  ✓  ", "bold green"), (message, "green")))

    def summary(self, tests: dict[str, str], results: dict[str, str], report: Path) -> None:
        passed = sum(result == "PASS" for result in results.values())
        total = len(tests)
        complete = passed == total
        color = "green" if complete else "red"

        rows = Table.grid(padding=(0, 1))
        rows.add_column()
        rows.add_column(ratio=1)
        for key, title in tests.items():
            status = results.get(key)
            mark, style = {"PASS": ("✓", "green"), "FAIL": ("×", "red")}.get(status, ("·", "dim"))
            rows.add_row(Text(mark, style=style), Text(title, style=style))

        self.console.print()
        self.console.print(Panel(
            Group(
                Text(f"{passed} de {total} pruebas superadas", style=f"bold {color}"),
                ProgressBar(total=total, completed=passed, complete_style="green", finished_style="green"),
                Text(),
                rows,
            ),
            title="Sesión completada" if complete else "Sesión interrumpida",
            title_align="left",
            border_style=color,
            box=box.ROUNDED,
            width=min(self.console.width, 72),
        ))
        display_path = report.relative_to(Path.cwd()) if report.is_relative_to(Path.cwd()) else report
        self.console.print(Text.assemble(("Informe  ", "dim"), (str(display_path), "cyan")))
