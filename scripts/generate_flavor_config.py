#!/usr/bin/env python3
"""Generate SolarOS package configuration from a flavor TOML file."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys
import tomllib

from solaros_components import BuiltinComponent, load_builtin_components, selected_components


DEFAULT_PACKAGE_CATALOG = Path(__file__).resolve().parents[1] / "packages" / "solar_os_packages.toml"


@dataclass(frozen=True)
class PackageDef:
    label: str
    depends: tuple[str, ...]
    sources: tuple[str, ...]
    requires: tuple[str, ...]
    targets: tuple[str, ...]
    expansion_drivers: tuple[str, ...]
    capabilities: tuple[str, ...]
    any_capabilities: tuple[str, ...]
    core: bool = False
    layouts: tuple[str, ...] = ()


@dataclass(frozen=True)
class GroupDef:
    label: str
    category: str
    hidden: bool
    immutable: bool
    members: tuple[str, ...]
    triggers: tuple[str, ...]
    capabilities: tuple[str, ...]
    any_capabilities: tuple[str, ...]


@dataclass(frozen=True)
class PackageCatalog:
    groups: tuple[str, ...]
    packages: tuple[str, ...]
    group_defs: dict[str, GroupDef]
    package_defs: dict[str, PackageDef]
    components: tuple[BuiltinComponent, ...] = ()


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cmake_string(value: str | Path) -> str:
    text = str(value)
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace(";", "\\;") + '"'


def cmake_list(name: str, values: list[str]) -> str:
    if not values:
        return f"set({name})"
    lines = [f"set({name}"]
    lines.extend(f"    {cmake_string(value)}" for value in values)
    lines.append(")")
    return "\n".join(lines)


def write_if_changed(path: Path, content: str) -> None:
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def string_tuple(value: object, key: str) -> tuple[str, ...]:
    if value is None:
        return ()
    if not isinstance(value, list) or not all(isinstance(item, str) for item in value):
        raise ValueError(f"{key} must be a list of strings")
    return tuple(value)


def normalize_capability(value: str) -> str:
    return value.strip().lower().replace("-", "_")


def normalize_capability_tuple(values: tuple[str, ...]) -> tuple[str, ...]:
    return tuple(normalize_capability(value) for value in values if normalize_capability(value))


def normalize_target(value: str) -> str:
    return value.strip().lower().replace("-", "_")


def normalize_target_tuple(values: tuple[str, ...]) -> tuple[str, ...]:
    return tuple(normalize_target(value) for value in values if normalize_target(value))


def parse_capability_list(text: str) -> set[str]:
    return {
        normalize_capability(value)
        for value in text.replace(",", " ").split()
        if normalize_capability(value)
    }


def parse_package_list(text: str) -> set[str]:
    return {
        value.strip()
        for value in text.replace(",", " ").split()
        if value.strip()
    }


def package_macro(name: str) -> str:
    return f"SOLAR_OS_PACKAGE_{name.upper()}"


def default_package_label(name: str) -> str:
    prefix, _, rest = name.partition("_")
    return f"{prefix}.{rest.replace('_', '-')}"


def unique(values: list[str]) -> list[str]:
    seen: set[str] = set()
    result: list[str] = []
    for value in values:
        if value in seen:
            continue
        seen.add(value)
        result.append(value)
    return result


def load_catalog(path: Path) -> PackageCatalog:
    with path.open("rb") as file:
        data = tomllib.load(file)

    raw_groups = data.get("groups", {})
    raw_packages = data.get("packages", {})
    if not isinstance(raw_groups, dict) or not raw_groups:
        raise ValueError("package catalog has no [groups]")
    if not isinstance(raw_packages, dict) or not raw_packages:
        raise ValueError("package catalog has no [packages]")

    packages = tuple(raw_packages.keys())
    package_set = set(packages)
    package_defs: dict[str, PackageDef] = {}
    for name, raw in raw_packages.items():
        if not isinstance(raw, dict):
            raise ValueError(f"packages.{name} must be a table")
        if not isinstance(raw.get("core", False), bool):
            raise ValueError(f"packages.{name}.core must be a boolean")
        layouts = string_tuple(raw.get("layouts"), f"packages.{name}.layouts")
        if set(layouts) - {"ota", "single"}:
            raise ValueError(f"packages.{name}.layouts contains an unknown update layout")
        package_defs[name] = PackageDef(
            label=str(raw.get("label") or default_package_label(name)),
            depends=string_tuple(raw.get("depends"), f"packages.{name}.depends"),
            sources=string_tuple(raw.get("sources"), f"packages.{name}.sources"),
            requires=string_tuple(raw.get("requires"), f"packages.{name}.requires"),
            targets=normalize_target_tuple(
                string_tuple(raw.get("targets"), f"packages.{name}.targets")),
            expansion_drivers=string_tuple(
                raw.get("expansion_drivers"),
                f"packages.{name}.expansion_drivers"),
            capabilities=normalize_capability_tuple(
                string_tuple(raw.get("capabilities"), f"packages.{name}.capabilities")),
            any_capabilities=normalize_capability_tuple(
                string_tuple(raw.get("any_capabilities"),
                             f"packages.{name}.any_capabilities")),
            core=raw.get("core", False),
            layouts=layouts,
        )

    for name, package_def in package_defs.items():
        unknown_dependencies = sorted(set(package_def.depends) - package_set)
        if unknown_dependencies:
            raise ValueError(
                f"packages.{name} has unknown dependency/dependencies: "
                f"{', '.join(unknown_dependencies)}")

    expansion_driver_owners: dict[str, str] = {}
    for name, package_def in package_defs.items():
        for symbol in package_def.expansion_drivers:
            if not symbol.isidentifier():
                raise ValueError(
                    f"packages.{name}.expansion_drivers contains invalid C symbol: {symbol}")
            previous_owner = expansion_driver_owners.get(symbol)
            if previous_owner is not None:
                raise ValueError(
                    f"expansion driver symbol {symbol} is owned by both "
                    f"{previous_owner} and {name}")
            expansion_driver_owners[symbol] = name

    visiting: set[str] = set()
    visited: set[str] = set()

    def visit(package: str, path_stack: tuple[str, ...]) -> None:
        if package in visited:
            return
        if package in visiting:
            cycle_start = path_stack.index(package)
            cycle = path_stack[cycle_start:] + (package,)
            raise ValueError(f"package dependency cycle: {' -> '.join(cycle)}")
        visiting.add(package)
        for dependency in package_defs[package].depends:
            visit(dependency, path_stack + (package,))
        visiting.remove(package)
        visited.add(package)

    for package in packages:
        visit(package, ())

    groups = tuple(raw_groups.keys())
    group_defs: dict[str, GroupDef] = {}
    for name, raw in raw_groups.items():
        if not isinstance(raw, dict):
            raise ValueError(f"groups.{name} must be a table")
        members = string_tuple(raw.get("members"), f"groups.{name}.members")
        unknown_members = sorted(set(members) - package_set)
        if unknown_members:
            raise ValueError(f"groups.{name} has unknown member(s): {', '.join(unknown_members)}")
        triggers = string_tuple(raw.get("triggers"), f"groups.{name}.triggers")
        unknown_triggers = sorted(set(triggers) - package_set)
        if unknown_triggers:
            raise ValueError(f"groups.{name} has unknown trigger(s): {', '.join(unknown_triggers)}")
        group_sources = string_tuple(raw.get("sources"), f"groups.{name}.sources")
        group_requires = string_tuple(raw.get("requires"), f"groups.{name}.requires")
        if group_sources or group_requires:
            raise ValueError(
                f"groups.{name} cannot own sources or requirements; assign them to packages")
        group_defs[name] = GroupDef(
            label=str(raw.get("label") or name.replace("_", " ").title()),
            category=str(raw.get("category") or "Other"),
            hidden=bool(raw.get("hidden", False)),
            immutable=bool(raw.get("immutable", False)),
            members=members,
            triggers=triggers or members,
            capabilities=normalize_capability_tuple(
                string_tuple(raw.get("capabilities"), f"groups.{name}.capabilities")),
            any_capabilities=normalize_capability_tuple(
                string_tuple(raw.get("any_capabilities"),
                             f"groups.{name}.any_capabilities")),
        )

    immutable_groups = [name for name, group in group_defs.items() if group.immutable]
    if not immutable_groups:
        raise ValueError("package catalog must define an immutable bootstrap group")

    group_reachable = {
        package
        for group_def in group_defs.values()
        for package in group_def.members
    }
    pending = list(group_reachable)
    while pending:
        package = pending.pop()
        for dependency in package_defs[package].depends:
            if dependency not in group_reachable:
                group_reachable.add(dependency)
                pending.append(dependency)
    unreachable = sorted(package_set - group_reachable)
    if unreachable:
        raise ValueError(
            "package(s) not reachable from any group: " + ", ".join(unreachable))

    return PackageCatalog(
        groups=groups,
        packages=packages,
        group_defs=group_defs,
        package_defs=package_defs,
        components=load_builtin_components(path.resolve().parent.parent, package_defs),
    )


def load_flavor(path: Path,
                catalog: PackageCatalog) -> tuple[str, str, dict[str, bool], dict[str, bool]]:
    with path.open("rb") as file:
        data = tomllib.load(file)

    flavor = data.get("flavor", {})
    package_groups = data.get("groups", data.get("package_groups", {}))
    packages = data.get("packages", {})
    name = str(flavor.get("name") or path.stem)
    description = str(flavor.get("description") or "")

    groups_enabled = {group: False for group in catalog.groups}
    packages_enabled = {package: False for package in catalog.packages}
    package_overrides: dict[str, bool] = {}

    if not isinstance(package_groups, dict):
        raise ValueError("flavor groups must be a TOML table")
    unknown_groups = sorted(set(package_groups) - set(catalog.groups))
    if unknown_groups:
        raise ValueError(f"unknown package group key(s): {', '.join(unknown_groups)}")
    for group, value in package_groups.items():
        groups_enabled[group] = bool(value)

    unknown_packages: list[str] = []
    for key, value in packages.items():
        if key in catalog.group_defs:
            groups_enabled[key] = bool(value)
        elif key in catalog.package_defs:
            package_overrides[key] = bool(value)
        else:
            unknown_packages.append(key)
    if unknown_packages:
        raise ValueError(f"unknown package key(s): {', '.join(sorted(unknown_packages))}")

    for group, group_def in catalog.group_defs.items():
        if group_def.immutable:
            groups_enabled[group] = True

    for group, group_def in catalog.group_defs.items():
        if groups_enabled[group]:
            for member in group_def.members:
                packages_enabled[member] = True

    for package, value in package_overrides.items():
        packages_enabled[package] = value

    immutable_members = {
        member
        for group_def in catalog.group_defs.values()
        if group_def.immutable
        for member in group_def.members
    }
    immutable_members.update(name for name, spec in catalog.package_defs.items() if spec.core)
    disabled_immutable = sorted(
        package for package in immutable_members if package_overrides.get(package) is False)
    if disabled_immutable:
        raise ValueError(
            "core or immutable bootstrap package(s) cannot be disabled: "
            + ", ".join(disabled_immutable))
    for member in immutable_members:
        packages_enabled[member] = True

    changed = True
    while changed:
        changed = False
        for package, package_def in catalog.package_defs.items():
            if not packages_enabled[package]:
                continue
            for dependency in package_def.depends:
                if package_overrides.get(dependency) is False:
                    raise ValueError(
                        f"package {package} requires explicitly disabled package {dependency}")
                if not packages_enabled[dependency]:
                    packages_enabled[dependency] = True
                    changed = True

    groups_effective = dict(groups_enabled)
    for group, group_def in catalog.group_defs.items():
        if group_def.immutable:
            groups_effective[group] = True
        if any(packages_enabled[package] for package in group_def.triggers):
            groups_effective[group] = True

    return name, description, groups_effective, packages_enabled


def public_flavor_name(configured_name: str, override: str) -> str:
    name = override or configured_name
    if re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}", name) is None:
        raise ValueError(f"invalid flavor name: {name!r}")
    return name


def capabilities_supported(required: tuple[str, ...],
                           any_required: tuple[str, ...],
                           available: set[str]) -> bool:
    if any(capability not in available for capability in required):
        return False
    if any_required and not any(capability in available for capability in any_required):
        return False
    return True


def enable_required_packages(catalog: PackageCatalog,
                             packages_enabled: dict[str, bool],
                             required_packages: set[str]) -> dict[str, bool]:
    unknown = sorted(required_packages - set(catalog.packages))
    if unknown:
        raise ValueError(f"unknown board-required package(s): {', '.join(unknown)}")

    result = dict(packages_enabled)
    pending = list(required_packages)
    while pending:
        package = pending.pop()
        if result[package]:
            continue
        result[package] = True
        pending.extend(catalog.package_defs[package].depends)
    return result


def apply_update_layout(catalog: PackageCatalog,
                        packages_enabled: dict[str, bool],
                        layout: str) -> dict[str, bool]:
    """Add packages inherent to the physical update layout."""
    if layout not in {"ota", "single"}:
        raise ValueError(f"unknown update layout: {layout}")
    result = dict(packages_enabled)
    if layout == "ota":
        result = enable_required_packages(catalog, result, {"service_ota"})
    for name, spec in catalog.package_defs.items():
        if spec.layouts and layout not in spec.layouts:
            result[name] = False
    return prune_unavailable_dependencies(catalog, result)


def prune_unavailable_dependencies(catalog: PackageCatalog,
                                   packages_enabled: dict[str, bool]) -> dict[str, bool]:
    result = dict(packages_enabled)
    changed = True
    while changed:
        changed = False
        for name, spec in catalog.package_defs.items():
            if result[name] and any(not result[dependency] for dependency in spec.depends):
                result[name] = False
                changed = True
    return result


def apply_board_capability_pruning(catalog: PackageCatalog,
                                   groups_enabled: dict[str, bool],
                                   packages_enabled: dict[str, bool],
                                   available_capabilities: set[str]) -> tuple[dict[str, bool],
                                                                              dict[str, bool]]:
    pruned_packages = dict(packages_enabled)
    for package, package_def in catalog.package_defs.items():
        if not pruned_packages[package]:
            continue
        if not capabilities_supported(package_def.capabilities,
                                      package_def.any_capabilities,
                                      available_capabilities):
            pruned_packages[package] = False

    changed = True
    while changed:
        changed = False
        for package, package_def in catalog.package_defs.items():
            if not pruned_packages[package]:
                continue
            if any(not pruned_packages[dependency] for dependency in package_def.depends):
                pruned_packages[package] = False
                changed = True

    pruned_groups = dict(groups_enabled)
    for group, group_def in catalog.group_defs.items():
        if not pruned_groups[group]:
            continue
        if not capabilities_supported(group_def.capabilities,
                                      group_def.any_capabilities,
                                      available_capabilities):
            pruned_groups[group] = False
            continue
        if not group_def.immutable and not any(
                pruned_packages[package] for package in group_def.members):
            pruned_groups[group] = False

    for group, group_def in catalog.group_defs.items():
        if group_def.immutable:
            pruned_groups[group] = True
            continue
        if pruned_groups[group]:
            continue
        if capabilities_supported(group_def.capabilities,
                                  group_def.any_capabilities,
                                  available_capabilities) and any(
                                      pruned_packages[package]
                                      for package in group_def.triggers):
            pruned_groups[group] = True

    return pruned_groups, pruned_packages


def apply_target_pruning(catalog: PackageCatalog,
                         packages_enabled: dict[str, bool],
                         target: str) -> dict[str, bool]:
    normalized_target = normalize_target(target)
    if not normalized_target:
        raise ValueError("MCU target is required")

    pruned_packages = dict(packages_enabled)
    for package, package_def in catalog.package_defs.items():
        if (pruned_packages[package] and package_def.targets and
                normalized_target not in package_def.targets):
            pruned_packages[package] = False

    changed = True
    while changed:
        changed = False
        for package, package_def in catalog.package_defs.items():
            if not pruned_packages[package]:
                continue
            if any(not pruned_packages[dependency] for dependency in package_def.depends):
                pruned_packages[package] = False
                changed = True
    return pruned_packages


def collect_sources(catalog: PackageCatalog,
                    groups_enabled: dict[str, bool],
                    packages_enabled: dict[str, bool]) -> list[str]:
    sources: list[str] = []
    for package in catalog.packages:
        if packages_enabled[package]:
            sources.extend(catalog.package_defs[package].sources)
    return unique(sources)


def collect_requires(catalog: PackageCatalog,
                     groups_enabled: dict[str, bool],
                     packages_enabled: dict[str, bool]) -> list[str]:
    requires: list[str] = []
    for package in catalog.packages:
        if packages_enabled[package]:
            requires.extend(catalog.package_defs[package].requires)
    return unique(requires)


def collect_capabilities(catalog: PackageCatalog,
                         groups_enabled: dict[str, bool],
                         packages_enabled: dict[str, bool]) -> list[str]:
    capabilities: list[str] = []
    for group in catalog.groups:
        if groups_enabled[group]:
            capabilities.extend(catalog.group_defs[group].capabilities)
    for package in catalog.packages:
        if packages_enabled[package]:
            capabilities.extend(catalog.package_defs[package].capabilities)
    return unique(capabilities)


def collect_job_packages(catalog: PackageCatalog,
                         packages_enabled: dict[str, bool]) -> list[str]:
    return [
        package
        for package in catalog.packages
        if packages_enabled[package] and package.startswith("job_")
    ]


def collect_expansion_drivers(catalog: PackageCatalog,
                              packages_enabled: dict[str, bool]) -> list[str]:
    drivers: list[str] = []
    for package in catalog.packages:
        if packages_enabled[package]:
            drivers.extend(catalog.package_defs[package].expansion_drivers)
    return unique(drivers)


def generate_header(name: str,
                    description: str,
                    groups_enabled: dict[str, bool],
                    packages_enabled: dict[str, bool],
                    catalog: PackageCatalog,
                    source: Path,
                    package_catalog: Path) -> str:
    enabled_groups = [group for group in catalog.groups if groups_enabled[group]]
    enabled_packages = [package for package in catalog.packages if packages_enabled[package]]
    enabled_package_labels = [catalog.package_defs[package].label for package in enabled_packages]
    enabled_job_count = len(collect_job_packages(catalog, packages_enabled))
    expansion_drivers = collect_expansion_drivers(catalog, packages_enabled)
    lines = [
        "/* Generated by scripts/generate_flavor_config.py. Do not edit. */",
        "#pragma once",
        "",
        f"#define SOLAR_OS_FLAVOR_NAME {c_string(name)}",
        f"#define SOLAR_OS_FLAVOR_DESCRIPTION {c_string(description)}",
        f"#define SOLAR_OS_FLAVOR_FILE {c_string(str(source))}",
        f"#define SOLAR_OS_PACKAGE_CATALOG_FILE {c_string(str(package_catalog))}",
        f"#define SOLAR_OS_PACKAGE_GROUP_LIST {c_string(' '.join(enabled_groups))}",
        f"#define SOLAR_OS_PACKAGE_LIST {c_string(' '.join(enabled_package_labels))}",
        f"#define SOLAR_OS_PACKAGE_ID_LIST {c_string(' '.join(enabled_packages))}",
        f"#define SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES {c_string(' '.join(collect_capabilities(catalog, groups_enabled, packages_enabled)))}",
        f"#define SOLAR_OS_JOBS_MAX {enabled_job_count}",
        "",
    ]
    if expansion_drivers:
        lines.append("#define SOLAR_OS_EXPANSION_DRIVER_SYMBOLS(X) \\")
        for index, symbol in enumerate(expansion_drivers):
            suffix = " \\" if index + 1 < len(expansion_drivers) else ""
            lines.append(f"    X({symbol}){suffix}")
    else:
        lines.append("#define SOLAR_OS_EXPANSION_DRIVER_SYMBOLS(X)")
    lines.append("")
    components = selected_components(catalog.components, packages_enabled)
    lines.append("#define SOLAR_OS_BUILTIN_COMPONENTS(X)" + (" \\" if components else ""))
    for index, component in enumerate(components):
        dependencies = "NULL"
        if component.dependencies:
            rows = ", ".join("{" + c_string(identity) + ", " + c_string(version) + "}"
                             for identity, version in component.dependencies)
            dependencies = "((const solar_os_component_dependency_t[]){" + rows + "})"
        row = ["SOLAR_OS_MODULE_TYPE_" + component.type.upper(), c_string(component.id),
               c_string(component.name), c_string(component.version), str(component.lifecycle_abi),
               component.entry, str(len(component.dependencies)), dependencies, "&" + component.manifest if component.manifest else "NULL"]
        lines.append("    X(" + ", ".join(row) + ")" + (" \\" if index + 1 < len(components) else ""))
    manifests = [component.manifest for component in components if component.manifest]
    lines.append("#define SOLAR_OS_BUILTIN_APP_MANIFESTS(X)" + (" \\" if manifests else ""))
    for index, manifest in enumerate(manifests):
        lines.append("    X(" + manifest + ")" + (" \\" if index + 1 < len(manifests) else ""))
    lines.append("#define SOLAR_OS_NATIVE_FOREGROUND_ENABLED (SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES || " +
                 str(int(bool(manifests))) + ")")
    lines.append("")
    for group in catalog.groups:
        lines.append(f"#define {package_macro(group)} {1 if groups_enabled[group] else 0}")
    lines.append("")
    for package in catalog.packages:
        lines.append(f"#define {package_macro(package)} {1 if packages_enabled[package] else 0}")
    lines.append("")
    return "\n".join(lines)


def generate_cmake(name: str,
                   description: str,
                   groups_enabled: dict[str, bool],
                   packages_enabled: dict[str, bool],
                   catalog: PackageCatalog,
                   source: Path,
                   package_catalog: Path) -> str:
    enabled_groups = [group for group in catalog.groups if groups_enabled[group]]
    enabled_package_labels = [
        catalog.package_defs[package].label
        for package in catalog.packages
        if packages_enabled[package]
    ]
    enabled_packages = [
        package for package in catalog.packages if packages_enabled[package]
    ]
    enabled_job_count = len(collect_job_packages(catalog, packages_enabled))
    lines = [
        "# Generated by scripts/generate_flavor_config.py. Do not edit.",
        f"set(SOLAR_OS_FLAVOR_NAME {cmake_string(name)})",
        f"set(SOLAR_OS_FLAVOR_DESCRIPTION {cmake_string(description)})",
        f"set(SOLAR_OS_FLAVOR_FILE {cmake_string(source)})",
        f"set(SOLAR_OS_PACKAGE_CATALOG_FILE {cmake_string(package_catalog)})",
        f"set(SOLAR_OS_PACKAGE_GROUP_LIST {cmake_string(' '.join(enabled_groups))})",
        f"set(SOLAR_OS_PACKAGE_LIST {cmake_string(' '.join(enabled_package_labels))})",
        f"set(SOLAR_OS_PACKAGE_ID_LIST {cmake_string(' '.join(enabled_packages))})",
        f"set(SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES {cmake_string(' '.join(collect_capabilities(catalog, groups_enabled, packages_enabled)))})",
        f"set(SOLAR_OS_JOBS_MAX {enabled_job_count})",
    ]
    for group in catalog.groups:
        lines.append(f"set({package_macro(group)} {1 if groups_enabled[group] else 0})")
    lines.append("")
    for package in catalog.packages:
        lines.append(f"set({package_macro(package)} {1 if packages_enabled[package] else 0})")
    lines.extend([
        "",
        cmake_list("SOLAR_OS_PACKAGE_SRCS",
                   collect_sources(catalog, groups_enabled, packages_enabled)),
        cmake_list("SOLAR_OS_PACKAGE_REQUIRES",
                   collect_requires(catalog, groups_enabled, packages_enabled)),
        cmake_list("SOLAR_OS_COMPONENT_BUILD_MANIFESTS", [str(component.build) for component
                   in selected_components(catalog.components, packages_enabled) if component.build]),
        "",
    ])
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--name-override", default="")
    parser.add_argument("--packages", default=DEFAULT_PACKAGE_CATALOG, type=Path)
    parser.add_argument("--board-capabilities", default="")
    parser.add_argument("--board-required-packages", default="")
    parser.add_argument("--layout", choices=("ota", "single"), default="ota")
    parser.add_argument("--target", required=True)
    parser.add_argument("--header", required=True, type=Path)
    parser.add_argument("--cmake", required=True, type=Path)
    args = parser.parse_args()

    try:
        catalog = load_catalog(args.packages)
        name, description, groups_enabled, packages_enabled = load_flavor(args.input, catalog)
        name = public_flavor_name(name, args.name_override)
        required_packages = parse_package_list(args.board_required_packages)
        packages_enabled = enable_required_packages(
            catalog,
            packages_enabled,
            required_packages,
        )
        packages_enabled = apply_update_layout(catalog, packages_enabled, args.layout)
        packages_enabled = apply_target_pruning(
            catalog,
            packages_enabled,
            args.target,
        )
        groups_enabled, packages_enabled = apply_board_capability_pruning(
            catalog,
            groups_enabled,
            packages_enabled,
            parse_capability_list(args.board_capabilities),
        )
        unavailable_required = sorted(
            package for package in required_packages if not packages_enabled[package]
        )
        if unavailable_required:
            raise ValueError(
                "board-required package(s) unavailable after capability pruning: "
                + ", ".join(unavailable_required)
            )
        if packages_enabled.get("app_cc") and not {"cc", "tinycc"} <= {component.id for component in catalog.components}:
            raise ValueError("the cc group requires the solaros-tinycc checkout; set SOLAROS_TINYCC_DIR")
        if packages_enabled.get("chat_transport_meshtastic") and not {"meshtastic", "meshtastic-worker", "messaging-meshtastic"} <= {component.id for component in catalog.components}:
            raise ValueError("the meshtastic group requires the solaros-meshtastic checkout; set SOLAROS_MESHTASTIC_DIR")
        write_if_changed(args.header,
                         generate_header(name,
                                         description,
                                         groups_enabled,
                                         packages_enabled,
                                         catalog,
                                         args.input,
                                         args.packages))
        write_if_changed(args.cmake,
                         generate_cmake(name,
                                        description,
                                        groups_enabled,
                                        packages_enabled,
                                        catalog,
                                        args.input,
                                        args.packages))
    except Exception as exc:
        print(f"generate_flavor_config.py: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
