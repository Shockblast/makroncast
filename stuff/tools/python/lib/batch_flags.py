"""Declarative flag parser for CLI commands.

Instead of manual `"--flag" in args` boilerplate across dozens of handlers,
define all flags once and get structured parsing + auto-help.

Usage:
    cook_cmd = CommandDef("cook", "Convert/process game assets")
    cook_cmd.group("tex", ["--png", "--pvr", "--dxt", "--dt"])
    cook_cmd.group("snd", ["--adpcm", "--wav", "--ogg"])
    cook_cmd.flag("--jobs", type="value", short="-j")
    cook_cmd.flag("--remove", type="bool")

    result = cook_cmd.parse(sys.argv[2:])
    if not result.ok:
        print(cook_cmd.help())
        sys.exit(1)
    if "tex" in result.groups:
        cmd_cook_tex(result.flags)
"""


class ParseResult:
    def __init__(self):
        self.groups: set[str] = set()
        self.flags: dict[str, bool | str | None] = {}
        self.rest: list[str] = []
        self.errors: list[str] = []

    @property
    def ok(self) -> bool:
        return not self.errors

    def __repr__(self) -> str:
        return (f"ParseResult(groups={self.groups}, flags={self.flags}, "
                f"rest={self.rest}, errors={self.errors})")


class CommandDef:
    """Defines the flag schema for a CLI command.

    Groups are format categories (e.g., "tex", "snd", "vid").
    If any flag in a group is present, that group is considered active.

    Flags are individual options with a type ("bool" or "value").
    """

    def __init__(self, name: str, desc: str = ""):
        self.name = name
        self.desc = desc
        self._groups: list[tuple[str, list[str]]] = []
        self._flags: dict[str, dict] = {}

    def group(self, name: str, flags: list[str], hidden: bool = False):
        """Define a format group. e.g., group("tex", ["--png", "--pvr"])"""
        self._groups.append((name, flags, hidden))

    def flag(self, name: str, type: str = "bool", short: str | None = None,
             desc: str = "", hidden: bool = False):
        """Define a modifier flag. type: "bool" or "value"."""
        self._flags[name] = {"type": type, "short": short, "desc": desc,
                             "hidden": hidden}

    def parse(self, args: list[str]) -> ParseResult:
        result = ParseResult()

        i = 0
        while i < len(args):
            a = args[i]

            # Check known flags
            if a in self._flags:
                info = self._flags[a]
                if info["type"] == "value":
                    if i + 1 < len(args):
                        i += 1
                        result.flags[a] = args[i]
                    else:
                        result.errors.append(f"{a} requires a value")
                else:
                    result.flags[a] = True
                i += 1
                continue

            # Check short aliases
            found_short = False
            for name, info in self._flags.items():
                if info.get("short") == a:
                    if info["type"] == "value":
                        if i + 1 < len(args):
                            i += 1
                            result.flags[name] = args[i]
                        else:
                            result.errors.append(f"{a} requires a value")
                    else:
                        result.flags[name] = True
                    found_short = True
                    break
            if found_short:
                i += 1
                continue

            # Check group flags
            found_group = False
            for gname, gflags, _hidden in self._groups:
                if a in gflags:
                    result.groups.add(gname)
                    result.flags[a] = True
                    found_group = True
                    break
            if found_group:
                i += 1
                continue

            # v = "value" style: --key=val or --key val
            if a.startswith("--") and "=" in a:
                key, val = a.split("=", 1)
                if key in self._flags and self._flags[key]["type"] == "value":
                    result.flags[key] = val
                    i += 1
                    continue

            # Unrecognized flag starting with --
            if a.startswith("--"):
                result.errors.append(f"unknown flag '{a}'")
                i += 1
                continue

            # Positional (rest)
            result.rest.append(a)
            i += 1

        # Set defaults for known flags (ensure all defined flags are in result)
        for name, info in self._flags.items():
            if name not in result.flags:
                result.flags[name] = False if info["type"] == "bool" else None
        for _, gflags, _hidden in self._groups:
            for name in gflags:
                if name not in result.flags:
                    result.flags[name] = False

        return result

    def help(self) -> str:
        lines = []
        if self.desc:
            lines.append(self.desc)
            lines.append("")
        lines.append(f"Usage: ./mkdc {self.name} <option> [options]")
        lines.append("")

        visible_groups = [(gname, gflags) for gname, gflags, hidden in self._groups
                          if not hidden]
        if visible_groups:
            lines.append("Format options:")
            for gname, gflags in visible_groups:
                lines.append(f"  {' '.join(gflags)}")
            lines.append("")

        visible_flags = [(n, i) for n, i in self._flags.items()
                         if not i.get("hidden")]
        if visible_flags:
            lines.append("Modifiers:")
            for name, info in visible_flags:
                short = info.get("short", "")
                desc = info.get("desc", "")
                prefix = f"  {name}"
                if short:
                    prefix += f", {short}"
                if info["type"] == "value":
                    prefix += " <value>"
                if desc:
                    prefix += f"  {desc}"
                lines.append(prefix)
            lines.append("")

        return "\n".join(lines)
