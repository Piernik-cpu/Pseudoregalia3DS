#!/usr/bin/env python3
"""Lightweight UE 5.1 .uasset/.uexp/.ubulk/.umap parser for Pseudoregalia3DS."""

from __future__ import annotations

import struct
from pathlib import Path
from typing import Any

UE_PACKAGE_MAGIC = 0x9E2A83C1


class BinaryReader:
    def __init__(self, data: bytes, pos: int = 0):
        self.data = data
        self.pos = pos

    def remaining(self) -> int:
        return len(self.data) - self.pos

    def seek(self, pos: int) -> None:
        self.pos = pos

    def read(self, n: int) -> bytes:
        out = self.data[self.pos : self.pos + n]
        if len(out) != n:
            raise EOFError(f"Requested {n} bytes at {self.pos}, got {len(out)}")
        self.pos += n
        return out

    def u8(self) -> int:
        v = self.data[self.pos]
        self.pos += 1
        return v

    def i8(self) -> int:
        v = struct.unpack_from("<b", self.data, self.pos)[0]
        self.pos += 1
        return v

    def u16(self) -> int:
        v = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return v

    def i16(self) -> int:
        v = struct.unpack_from("<h", self.data, self.pos)[0]
        self.pos += 2
        return v

    def u32(self) -> int:
        v = struct.unpack_from("<I", self.data, self.pos)[0]
        self.pos += 4
        return v

    def i32(self) -> int:
        v = struct.unpack_from("<i", self.data, self.pos)[0]
        self.pos += 4
        return v

    def u64(self) -> int:
        v = struct.unpack_from("<Q", self.data, self.pos)[0]
        self.pos += 8
        return v

    def i64(self) -> int:
        v = struct.unpack_from("<q", self.data, self.pos)[0]
        self.pos += 8
        return v

    def f32(self) -> float:
        v = struct.unpack_from("<f", self.data, self.pos)[0]
        self.pos += 4
        return v

    def f64(self) -> float:
        v = struct.unpack_from("<d", self.data, self.pos)[0]
        self.pos += 8
        return v

    def fstring(self) -> str:
        length = self.i32()
        if length == 0:
            return ""
        if length < 0:
            raw = self.read((-length) * 2)
            return raw.decode("utf-16-le", errors="replace").rstrip("\x00")
        raw = self.read(length)
        return raw.decode("utf-8", errors="replace").rstrip("\x00")

    def guid(self) -> str:
        return self.read(16).hex()


class UEPackage:
    def __init__(self, uasset_path: str | Path):
        self.path = Path(uasset_path)
        self.uasset_bytes = self.path.read_bytes()
        uexp_path = self.path.with_suffix(".uexp")
        self.uexp_bytes = uexp_path.read_bytes() if uexp_path.exists() else b""
        ubulk_path = self.path.with_suffix(".ubulk")
        self.ubulk_bytes = ubulk_path.read_bytes() if ubulk_path.exists() else b""

        self.full_bytes = self.uasset_bytes + self.uexp_bytes
        self.r = BinaryReader(self.full_bytes)

        self.summary = self._parse_summary()
        self.names = self._parse_names()
        self.imports = self._parse_imports()
        self.exports = self._parse_exports()

    def _parse_summary(self) -> dict[str, Any]:
        r = self.r
        r.seek(0)
        tag = r.u32()
        if tag != UE_PACKAGE_MAGIC:
            raise ValueError(f"Invalid uasset magic 0x{tag:08X} in {self.path}")
        legacy_ver = r.i32()
        legacy_ue3 = r.i32()
        ue4_ver = r.i32()
        ue5_ver = r.i32()
        lic_ver = r.i32()
        custom_ver_cnt = r.i32()
        for _ in range(custom_ver_cnt):
            r.read(20)  # FGuid(16) + int32 version

        total_header_size = r.i32()
        package_name = r.fstring()
        package_flags = r.u32()
        name_count = r.i32()
        name_offset = r.i32()
        soft_obj_count = r.i32()
        soft_obj_offset = r.i32()
        gatherable_count = r.i32()
        gatherable_offset = r.i32()
        export_count = r.i32()
        export_offset = r.i32()
        import_count = r.i32()
        import_offset = r.i32()
        depends_offset = r.i32()
        soft_pkg_refs_count = r.i32()
        soft_pkg_refs_offset = r.i32()
        searchable_names_offset = r.i32()
        thumbnail_table_offset = r.i32()
        guid = r.guid()
        gen_count = r.i32()
        for _ in range(gen_count):
            r.i32()  # ExportCount
            r.i32()  # NameCount
        # SavedByEngineVersion (FEngineVersion)
        for _ in range(2):
            r.u16(); r.u16(); r.u16(); r.u32(); r.fstring()
        compression_flags = r.u32()
        comp_chunks = r.i32()
        for _ in range(comp_chunks):
            r.read(16)
        package_source = r.u32()
        # AdditionalPackagesToCook (Wait: if AdditionalPackagesToCook is skipped when cooked, check offset)
        # In cooked UE5.1: AssetRegistryDataOffset follows PackageSource directly if FilterEditorOnly?
        # Wait: let's check AssetRegistryDataOffset vs NameOffset!
        asset_registry_offset = r.i32()
        bulk_data_start_offset = r.i64()
        world_tile_offset = r.i32()
        chunk_ids_cnt = r.i32()
        for _ in range(chunk_ids_cnt):
            r.i32()
        preload_dep_cnt = r.i32()
        preload_dep_offset = r.i32()
        names_ref_from_export = r.i32()
        payload_toc_offset = r.i64()

        return {
            "legacy_ver": legacy_ver,
            "ue4_ver": ue4_ver,
            "ue5_ver": ue5_ver,
            "total_header_size": total_header_size,
            "package_name": package_name,
            "package_flags": package_flags,
            "name_count": name_count,
            "name_offset": name_offset,
            "export_count": export_count,
            "export_offset": export_offset,
            "import_count": import_count,
            "import_offset": import_offset,
            "asset_registry_offset": asset_registry_offset,
            "bulk_data_start_offset": bulk_data_start_offset,
            "preload_dep_cnt": preload_dep_cnt,
            "preload_dep_offset": preload_dep_offset,
            "payload_toc_offset": payload_toc_offset,
            "end_of_summary": r.pos,
        }

    def _parse_names(self) -> list[str]:
        r = self.r
        r.seek(self.summary["name_offset"])
        names = []
        for _ in range(self.summary["name_count"]):
            s = r.fstring()
            r.u32()  # NonCasePreservingHash + CasePreservingHash (2x uint16)
            names.append(s)
        return names

    def fname(self, r: BinaryReader | None = None) -> str:
        if r is None:
            r = self.r
        idx = r.i32()
        num = r.i32()
        if idx < 0 or idx >= len(self.names):
            return f"<bad_name:{idx}>"
        base = self.names[idx]
        if num > 0:
            return f"{base}_{num - 1}"
        return base

    def _parse_imports(self) -> list[dict[str, Any]]:
        r = self.r
        r.seek(self.summary["import_offset"])
        imps = []
        for _ in range(self.summary["import_count"]):
            cls_pkg = self.fname(r)
            cls_name = self.fname(r)
            outer_idx = r.i32()
            obj_name = self.fname(r)
            b_optional = r.i32()  # UE5 bImportOptional
            imps.append({
                "class_package": cls_pkg,
                "class_name": cls_name,
                "outer_index": outer_idx,
                "object_name": obj_name,
                "optional": bool(b_optional),
            })
        return imps

    def _parse_exports(self) -> list[dict[str, Any]]:
        r = self.r
        r.seek(self.summary["export_offset"])
        exps = []
        for i in range(self.summary["export_count"]):
            cls_idx = r.i32()
            super_idx = r.i32()
            tmpl_idx = r.i32()
            outer_idx = r.i32()
            obj_name = self.fname(r)
            obj_flags = r.u32()
            serial_size = r.i64()
            serial_offset = r.i64()
            b_forced_export = r.i32()
            b_not_for_client = r.i32()
            b_not_for_server = r.i32()
            b_is_inherited = r.i32()
            pkg_flags = r.u32()
            b_not_always_loaded = r.i32()
            b_is_asset = r.i32()
            b_gen_pub_hash = r.i32()
            first_exp_dep = r.i32()
            ser_before_ser_deps = r.i32()
            cre_before_ser_deps = r.i32()
            ser_before_cre_deps = r.i32()
            cre_before_cre_deps = r.i32()
            exps.append({
                "index": i + 1,
                "class_index": cls_idx,
                "super_index": super_idx,
                "template_index": tmpl_idx,
                "outer_index": outer_idx,
                "object_name": obj_name,
                "object_flags": obj_flags,
                "serial_size": serial_size,
                "serial_offset": serial_offset,
                "is_asset": bool(b_is_asset),
            })
        return exps

    def resolve_index(self, idx: int) -> str:
        if idx == 0:
            return "None"
        if idx < 0:
            i = -idx - 1
            if i < len(self.imports):
                return self.imports[i]["object_name"]
            return f"<import:{idx}>"
        i = idx - 1
        if i < len(self.exports):
            return self.exports[i]["object_name"]
        return f"<export:{idx}>"

    def export_class_name(self, exp: dict[str, Any]) -> str:
        return self.resolve_index(exp["class_index"])

    def read_property_list(self, r: BinaryReader, max_end: int) -> dict[str, Any]:
        props: dict[str, Any] = {}
        while r.pos < max_end:
            name = self.fname(r)
            if name == "None" or name.startswith("<bad_name:"):
                break
            prop_type = self.fname(r)
            size = r.i32()
            arr_idx = r.i32()

            # PropertyTag extra metadata by type
            extra: dict[str, Any] = {}
            if prop_type == "StructProperty":
                extra["struct_name"] = self.fname(r)
                extra["struct_guid"] = r.guid()
            elif prop_type == "BoolProperty":
                extra["bool_val"] = bool(r.u8())
            elif prop_type == "ByteProperty":
                extra["enum_name"] = self.fname(r)
            elif prop_type == "EnumProperty":
                extra["enum_name"] = self.fname(r)
            elif prop_type == "ArrayProperty":
                extra["inner_type"] = self.fname(r)
            elif prop_type == "SetProperty":
                extra["elem_type"] = self.fname(r)
            elif prop_type == "MapProperty":
                extra["key_type"] = self.fname(r)
                extra["val_type"] = self.fname(r)

            has_prop_guid = r.u8()
            if has_prop_guid:
                r.read(16)

            val_start = r.pos
            val_end = val_start + size
            val = self._read_property_value(r, prop_type, size, extra, val_end)
            r.seek(val_end)

            key = name if arr_idx == 0 else f"{name}[{arr_idx}]"
            props[key] = val
        return props

    def _read_property_value(
        self, r: BinaryReader, prop_type: str, size: int, extra: dict[str, Any], val_end: int
    ) -> Any:
        if prop_type == "BoolProperty":
            return extra["bool_val"]
        if size == 0:
            return None
        if prop_type == "IntProperty":
            return r.i32()
        if prop_type == "UInt32Property":
            return r.u32()
        if prop_type == "Int64Property":
            return r.i64()
        if prop_type == "UInt64Property":
            return r.u64()
        if prop_type == "FloatProperty":
            return r.f32()
        if prop_type == "DoubleProperty":
            return r.f64()
        if prop_type == "Int16Property":
            return r.i16()
        if prop_type == "UInt16Property":
            return r.u16()
        if prop_type == "Int8Property":
            return r.i8()
        if prop_type == "ByteProperty":
            if extra.get("enum_name", "None") != "None" and size == 8:
                return self.fname(r)
            return r.u8()
        if prop_type == "EnumProperty":
            return self.fname(r)
        if prop_type == "NameProperty":
            return self.fname(r)
        if prop_type == "StrProperty":
            return r.fstring()
        if prop_type == "ObjectProperty":
            idx = r.i32()
            return {"ref": idx, "name": self.resolve_index(idx)}
        if prop_type == "SoftObjectProperty":
            asset_path = self.fname(r)
            pkg_name = self.fname(r) if r.pos + 8 <= val_end else ""
            sub_path = r.fstring() if r.pos + 4 <= val_end else ""
            return {"asset_path": f"{asset_path}.{pkg_name}", "sub_path": sub_path}
        if prop_type == "TextProperty":
            flags = r.u32()
            hist_type = r.i8()
            if hist_type == -1:  # None
                has_cul = r.i32()
                if has_cul:
                    return r.fstring()
                return ""
            if hist_type == 0:  # Base
                ns = r.fstring()
                key = r.fstring()
                src = r.fstring()
                return src
            return f"<Text:hist={hist_type}>"
        if prop_type == "StructProperty":
            sname = extra.get("struct_name", "")
            return self._read_struct(r, sname, size, val_end)
        if prop_type == "ArrayProperty":
            inner = extra.get("inner_type", "")
            cnt = r.i32()
            if inner == "StructProperty" and r.pos < val_end:
                # Tagged inner struct array header in UE4/5
                _elem_name = self.fname(r)
                _elem_type = self.fname(r)
                _total_sz = r.i32()
                _arr_idx = r.i32()
                sname = self.fname(r)
                _sguid = r.guid()
                _has_guid = r.u8()
                out = []
                for _ in range(cnt):
                    out.append(self._read_struct(r, sname, 0, val_end))
                return out
            out = []
            for _ in range(cnt):
                if inner == "ObjectProperty":
                    idx = r.i32()
                    out.append({"ref": idx, "name": self.resolve_index(idx)})
                elif inner == "NameProperty":
                    out.append(self.fname(r))
                elif inner == "StrProperty":
                    out.append(r.fstring())
                elif inner == "TextProperty":
                    _tflags = r.u32()
                    ht = r.i8()
                    if ht == -1:
                        hc = r.i32()
                        out.append(r.fstring() if hc else "")
                    elif ht == 0:
                        _ns = r.fstring()
                        _key = r.fstring()
                        out.append(r.fstring())
                    else:
                        out.append("")
                elif inner == "IntProperty":
                    out.append(r.i32())
                elif inner == "FloatProperty":
                    out.append(r.f32())
                elif inner == "DoubleProperty":
                    out.append(r.f64())
                elif inner == "ByteProperty":
                    out.append(r.u8())
                elif inner == "EnumProperty":
                    out.append(self.fname(r))
                else:
                    break
            return out
        return f"<{prop_type}:{size}B>"

    def _read_struct(self, r: BinaryReader, sname: str, size: int, val_end: int) -> Any:
        if sname == "Vector":
            if size == 12:
                return [r.f32(), r.f32(), r.f32()]
            return [r.f64(), r.f64(), r.f64()]
        if sname == "Vector2D":
            if size == 8:
                return [r.f32(), r.f32()]
            return [r.f64(), r.f64()]
        if sname == "Rotator":
            if size == 12:
                return [r.f32(), r.f32(), r.f32()]
            return [r.f64(), r.f64(), r.f64()]
        if sname == "Quat":
            if size == 16:
                return [r.f32(), r.f32(), r.f32(), r.f32()]
            return [r.f64(), r.f64(), r.f64(), r.f64()]
        if sname == "LinearColor":
            return [r.f32(), r.f32(), r.f32(), r.f32()]
        if sname == "Color":
            b, g, red, a = r.u8(), r.u8(), r.u8(), r.u8()
            return [red, g, b, a]
        if sname == "Guid":
            return r.guid()
        if sname == "RichCurveKey":
            interp = r.u8()
            tangent_mode = r.u8()
            tangent_weight_mode = r.u8()
            time_v = r.f32()
            val = r.f32()
            arrive = r.f32()
            arrive_w = r.f32()
            leave = r.f32()
            leave_w = r.f32()
            return {
                "interp": interp,
                "time": round(time_v, 6),
                "value": round(val, 6),
                "arrive_tangent": round(arrive, 6),
                "leave_tangent": round(leave, 6),
            }
        # Generic tagged struct
        return self.read_property_list(r, val_end)
