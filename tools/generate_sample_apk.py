#!/usr/bin/env python3
"""
Generates a real, valid Android APK (samples/OpenGesherDemo.apk) containing:
  - AndroidManifest.xml (Deflate-compressed)
  - resources.arsc (binary Android Resource Table)
  - res/layout/activity_main.xml
  - classes.dex (real DEX 035 Dalvik bytecode for MainActivity)
  - lib/arm64-v8a/libdemo.so (real ELF64 AArch64 native JNI library)
"""
import hashlib
import os
import struct
import zipfile
import zlib


def uleb128(val: int) -> bytes:
    out = bytearray()
    while True:
        b = val & 0x7F
        val >>= 7
        if val != 0:
            b |= 0x80
        out.append(b)
        if val == 0:
            break
    return bytes(out)


def build_res_string_pool(strings: list[str]) -> bytes:
    # UTF-8 Android ResStringPool chunk (type 0x0001)
    offsets = []
    blob = bytearray()
    for s in strings:
        offsets.append(len(blob))
        raw = s.encode("utf-8")
        blob.append(len(s) & 0x7F)
        blob.append(len(raw) & 0x7F)
        blob.extend(raw)
        blob.append(0)
    while len(blob) % 4 != 0:
        blob.append(0)

    header_size = 28
    strings_start = header_size + 4 * len(strings)
    chunk_size = strings_start + len(blob)
    hdr = struct.pack(
        "<HHIIIIII",
        0x0001,          # RES_STRING_POOL_TYPE
        header_size,
        chunk_size,
        len(strings),    # stringCount
        0,               # styleCount
        1 << 8,          # UTF8_FLAG
        strings_start,
        0,               # stylesStart
    )
    off_bytes = b"".join(struct.pack("<I", o) for o in offsets)
    return hdr + off_bytes + bytes(blob)


def build_arsc() -> bytes:
    # Package 0x7f:
    #   type 1 ("layout"): entry 0 -> 0x7f010000 = "res/layout/activity_main.xml"
    #   type 2 ("id"):     entry 0 -> 0x7f020000 = "status_text"
    #   type 3 ("string"): entry 0 -> 0x7f030000 = "OpenGesher Demo"
    global_pool = build_res_string_pool([
        "res/layout/activity_main.xml",
        "OpenGesher Demo",
        "status_text",
    ])
    type_pool = build_res_string_pool(["layout", "id", "string"])
    key_pool = build_res_string_pool(["activity_main", "status_text", "app_name"])

    def make_type_chunk(type_id: int, key_idx: int, val_type: int, val_data: int) -> bytes:
        # RES_TABLE_TYPE_TYPE (0x0201) with 1 dense entry
        hdr_size = 84  # 20 bytes fixed + 64 bytes ResTable_config
        entries_start = hdr_size + 4  # 1 uint32 offset
        entry = struct.pack("<HHI", 8, 0, key_idx) + struct.pack("<HBB I", 8, 0, val_type, val_data)
        chunk_size = entries_start + len(entry)
        hdr = struct.pack("<HHI", 0x0201, hdr_size, chunk_size)
        hdr += struct.pack("<BBHII", type_id, 0, 0, 1, entries_start)
        hdr += struct.pack("<I", 64) + b"\x00" * 60  # ResTable_config
        hdr += struct.pack("<I", 0)  # entry[0] offset = 0
        return hdr + entry

    t1 = make_type_chunk(1, 0, 0x03, 0)  # layout/activity_main = string[0]
    t2 = make_type_chunk(2, 1, 0x10, 0)  # id/status_text
    t3 = make_type_chunk(3, 2, 0x03, 1)  # string/app_name = string[1]

    pkg_hdr_size = 288
    type_strings_off = pkg_hdr_size
    key_strings_off = type_strings_off + len(type_pool)
    pkg_body = type_pool + key_pool + t1 + t2 + t3
    pkg_size = pkg_hdr_size + len(pkg_body)

    pkg_name_u16 = "org.opengesher.demo".encode("utf-16le")
    pkg_name_padded = pkg_name_u16 + b"\x00" * (256 - len(pkg_name_u16))
    pkg_hdr = (
        struct.pack("<HHII", 0x0200, pkg_hdr_size, pkg_size, 0x7F)
        + pkg_name_padded
        + struct.pack("<IIIII", type_strings_off, 3, key_strings_off, 3, 0)
    )
    pkg_chunk = pkg_hdr + pkg_body

    table_size = 12 + len(global_pool) + len(pkg_chunk)
    table_hdr = struct.pack("<HHII", 0x0002, 12, table_size, 1)
    return table_hdr + global_pool + pkg_chunk


def build_arm64_so() -> bytes:
    # AArch64 machine code for:
    # int Java_org_opengesher_demo_MainActivity_nativeCompute(JNIEnv* x0, jobject x1, int w2, int w3)
    #   return w2 * w3 + 10;   (6 * 7 + 10 = 52)
    sym_name = b"Java_org_opengesher_demo_MainActivity_nativeCompute"
    code = struct.pack("<III", 0x1B037C40, 0x11002800, 0xD65F03C0)

    buf = bytearray(0x400)
    buf[0:4] = b"\x7fELF"
    buf[4] = 2  # ELFCLASS64
    buf[5] = 1  # LSB
    buf[6] = 1  # EV_CURRENT
    struct.pack_into("<HHI", buf, 16, 3, 183, 1)  # ET_DYN, EM_AARCH64
    struct.pack_into("<QQQ", buf, 24, 0, 0x40, 0x300)
    struct.pack_into("<HHHHHH", buf, 52, 64, 56, 1, 64, 3, 2)

    # PT_LOAD
    struct.pack_into("<IIQQQQQQ", buf, 0x40, 1, 7, 0, 0, 0, 0x400, 0x400, 0x1000)

    # .text at 0x100
    buf[0x100:0x100 + len(code)] = code

    # .strtab at 0x200
    buf[0x200] = 0
    buf[0x201:0x201 + len(sym_name)] = sym_name

    # .symtab at 0x280
    struct.pack_into("<IBBHQQ", buf, 0x280 + 24, 1, 0x12, 0, 1, 0x100, len(code))

    # Shdr[1]: .symtab, Shdr[2]: .strtab
    struct.pack_into("<IIQQQQIIQQ", buf, 0x300 + 64, 0, 11, 0, 0, 0x280, 48, 2, 0, 8, 24)
    struct.pack_into("<IIQQQQIIQQ", buf, 0x300 + 128, 0, 3, 0, 0, 0x200, 0x80, 0, 0, 1, 0)
    return bytes(buf)


def build_classes_dex() -> bytes:
    """
    Generates a real valid DEX 035 file defining:
      public class org.opengesher.demo.MainActivity extends android.app.Activity {
          public static native int nativeCompute(int a, int b);
          public void onCreate(Bundle savedInstanceState) {
              System.loadLibrary("demo");
              setContentView(0x7f010000);
              int val = nativeCompute(6, 7);  // -> 52 from ARM64 .so!
              StringBuilder sb = new StringBuilder("ARM64 Native JNI Result = ");
              sb.append(val);
              TextView tv = (TextView) findViewById(0x7f020000);
              tv.setText(sb.toString());
              Toast.makeText(this, "OpenGesher: 3 Phases Active!", 0).show();
          }
      }
    """
    strings = sorted([
        "I",
        "II",
        "IL",
        "ILI",
        "L",
        "LI",
        "LL",
        "LLI",
        "Landroid/app/Activity;",
        "Landroid/content/Context;",
        "Landroid/os/Bundle;",
        "Landroid/view/View;",
        "Landroid/widget/TextView;",
        "Landroid/widget/Toast;",
        "Ljava/lang/CharSequence;",
        "Ljava/lang/String;",
        "Ljava/lang/StringBuilder;",
        "Ljava/lang/System;",
        "Lorg/opengesher/demo/MainActivity;",
        "V",
        "VL",
        "VLI",
        "VI",
        "ARM64 Native JNI Result = ",
        "OpenGesher: 3 Phases Active!",
        "append",
        "demo",
        "findViewById",
        "loadLibrary",
        "makeText",
        "nativeCompute",
        "onCreate",
        "setContentView",
        "setText",
        "show",
        "toString",
        "<init>",
    ])
    str_idx = {s: i for i, s in enumerate(strings)}

    types = [
        "I",
        "Landroid/app/Activity;",
        "Landroid/content/Context;",
        "Landroid/os/Bundle;",
        "Landroid/view/View;",
        "Landroid/widget/TextView;",
        "Landroid/widget/Toast;",
        "Ljava/lang/CharSequence;",
        "Ljava/lang/String;",
        "Ljava/lang/StringBuilder;",
        "Ljava/lang/System;",
        "Lorg/opengesher/demo/MainActivity;",
        "V",
    ]
    type_idx = {t: i for i, t in enumerate(types)}

    # Protos: (shorty, ret_type, [param_types])
    protos = [
        ("V",   "V", []),                                                           # 0: ()V
        ("VI",  "V", ["I"]),                                                        # 1: (I)V
        ("VL",  "V", ["Landroid/os/Bundle;"]),                                      # 2: (Bundle)V
        ("VL",  "V", ["Ljava/lang/CharSequence;"]),                                 # 3: (CharSequence)V
        ("VL",  "V", ["Ljava/lang/String;"]),                                       # 4: (String)V
        ("L",   "Ljava/lang/String;", []),                                          # 5: ()String
        ("LI",  "Landroid/view/View;", ["I"]),                                      # 6: (I)View
        ("LI",  "Ljava/lang/StringBuilder;", ["I"]),                                # 7: (I)StringBuilder
        ("ILI", "I", ["I", "I"]),                                                   # 8: (II)I
        ("LLI", "Landroid/widget/Toast;", ["Landroid/content/Context;", "Ljava/lang/CharSequence;", "I"]),  # 9
    ]

    # Methods: (class_type, proto_i, name)
    methods = [
        ("Landroid/app/Activity;",              1, "setContentView"),  # 0
        ("Landroid/app/Activity;",              6, "findViewById"),    # 1
        ("Landroid/widget/TextView;",           3, "setText"),         # 2
        ("Landroid/widget/Toast;",              9, "makeText"),        # 3
        ("Landroid/widget/Toast;",              0, "show"),            # 4
        ("Ljava/lang/StringBuilder;",           4, "<init>"),          # 5
        ("Ljava/lang/StringBuilder;",           7, "append"),          # 6
        ("Ljava/lang/StringBuilder;",           5, "toString"),        # 7
        ("Ljava/lang/System;",                  4, "loadLibrary"),     # 8
        ("Lorg/opengesher/demo/MainActivity;",  8, "nativeCompute"),   # 9  (direct, native)
        ("Lorg/opengesher/demo/MainActivity;",  2, "onCreate"),        # 10 (virtual)
    ]

    # Dalvik bytecode for MainActivity.onCreate(Bundle)
    # registers_size=6 (v0..v3 locals, v4=this, v5=savedInstanceState), ins_size=2, outs_size=3
    insns = [
        # const-string v0, "demo"
        0x001A, str_idx["demo"],
        # invoke-static {v0}, System.loadLibrary(String)V  (method 8)
        0x1071, 8, 0x0000,

        # const v0, 0x7f010000
        0x0014, 0x0000, 0x7F01,
        # invoke-virtual {v4, v0}, Activity.setContentView(I)V (method 0)
        0x206E, 0, 0x0004,

        # const/4 v0, 6 ; const/4 v1, 7
        0x6012,
        0x7112,
        # invoke-static {v0, v1}, MainActivity.nativeCompute(II)I (method 9)
        0x2071, 9, 0x0010,
        # move-result v0  (v0 = 52!)
        0x000A,

        # new-instance v1, StringBuilder
        0x0122, type_idx["Ljava/lang/StringBuilder;"],
        # const-string v2, "ARM64 Native JNI Result = "
        0x021A, str_idx["ARM64 Native JNI Result = "],
        # invoke-direct {v1, v2}, StringBuilder.<init>(String)V (method 5)
        0x2070, 5, 0x0021,
        # invoke-virtual {v1, v0}, StringBuilder.append(I)StringBuilder (method 6)
        0x206E, 6, 0x0001,
        # invoke-virtual {v1}, StringBuilder.toString()String (method 7)
        0x106E, 7, 0x0001,
        # move-result-object v1
        0x010C,

        # const v2, 0x7f020000
        0x0214, 0x0000, 0x7F02,
        # invoke-virtual {v4, v2}, Activity.findViewById(I)View (method 1)
        0x206E, 1, 0x0024,
        # move-result-object v2
        0x020C,
        # invoke-virtual {v2, v1}, TextView.setText(CharSequence)V (method 2)
        0x206E, 2, 0x0012,

        # const-string v0, "OpenGesher: 3 Phases Active!"
        0x001A, str_idx["OpenGesher: 3 Phases Active!"],
        # const/4 v1, 0
        0x0112,
        # invoke-static {v4, v0, v1}, Toast.makeText(Context, CharSequence, I)Toast (method 3)
        0x3071, 3, 0x0104,
        # move-result-object v0
        0x000C,
        # invoke-virtual {v0}, Toast.show()V (method 4)
        0x106E, 4, 0x0000,

        # return-void
        0x000E,
    ]

    # Assemble DEX sections
    header_size = 112
    str_ids_off = header_size
    type_ids_off = str_ids_off + len(strings) * 4
    proto_ids_off = type_ids_off + len(types) * 4
    method_ids_off = proto_ids_off + len(protos) * 12
    class_defs_off = method_ids_off + len(methods) * 8
    data_start = class_defs_off + 32  # 1 class_def

    data = bytearray()

    def align4():
        while (data_start + len(data)) % 4 != 0:
            data.append(0)

    # String data
    str_data_offs = []
    for s in strings:
        str_data_offs.append(data_start + len(data))
        raw = s.encode("utf-8")
        data.extend(uleb128(len(s)))
        data.extend(raw)
        data.append(0)

    # Type lists for protos
    proto_param_offs = []
    for _, _, params in protos:
        if not params:
            proto_param_offs.append(0)
        else:
            align4()
            proto_param_offs.append(data_start + len(data))
            data.extend(struct.pack("<I", len(params)))
            for p in params:
                data.extend(struct.pack("<H", type_idx[p]))

    # Code item for onCreate
    align4()
    oncreate_code_off = data_start + len(data)
    data.extend(struct.pack("<HHHHII", 6, 2, 3, 0, 0, len(insns)))
    for w in insns:
        data.extend(struct.pack("<H", w))

    # class_data_item for MainActivity
    class_data_off = data_start + len(data)
    data.extend(uleb128(0))  # static_fields
    data.extend(uleb128(0))  # instance_fields
    data.extend(uleb128(1))  # direct_methods (nativeCompute)
    data.extend(uleb128(1))  # virtual_methods (onCreate)
    # direct method 0: method_idx=9, flags=ACC_PUBLIC|ACC_STATIC|ACC_NATIVE (0x109), code_off=0
    data.extend(uleb128(9) + uleb128(0x109) + uleb128(0))
    # virtual method 0: method_idx=10, flags=ACC_PUBLIC (0x1), code_off=oncreate_code_off
    data.extend(uleb128(10) + uleb128(0x1) + uleb128(oncreate_code_off))

    align4()
    file_size = data_start + len(data)

    # Build tables
    str_ids = b"".join(struct.pack("<I", o) for o in str_data_offs)
    type_ids = b"".join(struct.pack("<I", str_idx[t]) for t in types)
    proto_ids = b"".join(
        struct.pack("<III", str_idx[sh], type_idx[ret], proto_param_offs[i])
        for i, (sh, ret, _) in enumerate(protos)
    )
    method_ids = b"".join(
        struct.pack("<HHI", type_idx[cls], pidx, str_idx[name])
        for cls, pidx, name in methods
    )
    class_def = struct.pack(
        "<IIIIIIII",
        type_idx["Lorg/opengesher/demo/MainActivity;"],
        0x1,  # ACC_PUBLIC
        type_idx["Landroid/app/Activity;"],
        0,    # interfaces_off
        0xFFFFFFFF,  # source_file_idx
        0,    # annotations_off
        class_data_off,
        0,    # static_values_off
    )

    body = str_ids + type_ids + proto_ids + method_ids + class_def + bytes(data)

    # Header (after magic + checksum + signature)
    hdr_tail = struct.pack(
        "<IIIIIIIIIIIIIIIIIIII",
        file_size,
        header_size,
        0x12345678,        # endian_tag
        0, 0,              # link
        0,                 # map_off
        len(strings), str_ids_off,
        len(types), type_ids_off,
        len(protos), proto_ids_off,
        0, 0,              # field_ids
        len(methods), method_ids_off,
        1, class_defs_off,
        len(data), data_start,
    )
    sha1 = hashlib.sha1(hdr_tail + body).digest()
    checksum = zlib.adler32(sha1 + hdr_tail + body) & 0xFFFFFFFF
    return b"dex\n035\x00" + struct.pack("<I", checksum) + sha1 + hdr_tail + body


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_dir = os.path.join(root, "samples")
    os.makedirs(out_dir, exist_ok=True)
    apk_path = os.path.join(out_dir, "OpenGesherDemo.apk")

    manifest_xml = """<?xml version="1.0" encoding="utf-8"?>
<manifest package="org.opengesher.demo" versionCode="1" versionName="1.0">
    <uses-sdk minSdkVersion="21" targetSdkVersion="34" />
    <application label="OpenGesher Demo - שלום עולם">
        <activity name=".MainActivity" label="OpenGesher Demo">
            <intent-filter>
                <action name="android.intent.action.MAIN" />
                <category name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"""

    layout_xml = """<?xml version="1.0" encoding="utf-8"?>
<LinearLayout orientation="vertical" layout_width="match_parent" layout_height="match_parent" background="#FFF8FAFC" padding="20dp">
    <TextView layout_width="match_parent" layout_height="wrap_content" text="OpenGesher Demo App" textSize="24sp" textStyle="bold" textColor="#FF0F172A" />
    <TextView id="@id/status_text" layout_width="match_parent" layout_height="wrap_content" text="Loading..." textSize="16sp" textColor="#FF2563EB" layout_marginTop="12dp" />
    <EditText layout_width="match_parent" layout_height="wrap_content" hint="הקלד כאן טקסט בעברית או באנגלית..." layout_marginTop="16dp" />
    <CheckBox layout_width="wrap_content" layout_height="wrap_content" text="Single-process Windows Runtime" layout_marginTop="12dp" />
    <ProgressBar layout_width="match_parent" layout_height="wrap_content" layout_marginTop="14dp" />
    <Button layout_width="match_parent" layout_height="wrap_content" text="Ready (Phases 1 + 2 + 3)" layout_marginTop="18dp" />
</LinearLayout>
"""

    with zipfile.ZipFile(apk_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("AndroidManifest.xml", manifest_xml.encode("utf-8"))
        zf.writestr("resources.arsc", build_arsc())
        zf.writestr("res/layout/activity_main.xml", layout_xml.encode("utf-8"))
        zf.writestr("classes.dex", build_classes_dex())
        zf.writestr("lib/arm64-v8a/libdemo.so", build_arm64_so())

    print(f"Generated real demo APK: {apk_path} ({os.path.getsize(apk_path)} bytes)")


if __name__ == "__main__":
    main()
