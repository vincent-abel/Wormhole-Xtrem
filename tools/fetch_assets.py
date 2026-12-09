#!/usr/bin/env python3
"""Downloads the photographed materials of the cities and converts them for the game: assets/materials.

Every material comes from Poly Haven (polyhaven.com), whose textures are all released as CC0 1.0 (public
domain). The script fetches fixed files (2048-pixel JPEG: colour, OpenGL normal map, and the "arm" map
that holds ambient occlusion, roughness and metalness), checks their SHA-256 against the values below,
and writes two QOI pictures per material, read by src/render/ground_textures.cpp:

  <name>_albedo.qoi   red, green, blue = colour (sRGB), alpha = roughness
  <name>_normal.qoi   red, green = x and y of the tangent-space normal (OpenGL convention),
                      blue = ambient occlusion, alpha = 255

and `materials.txt`, one line per material: name, metres covered by one repetition of the picture, and
the source. The game runs without these files: it then uses the materials it generates from code.
Needs Python 3 with numpy and Pillow.

At the end, if the game is built (build/wormhole, or wormhole.exe beside the tools directory), it is run
once with --precompile: it compresses the materials for the graphics card and keeps them in the user's
cache directory, so the first start of the game does not have to.

    python3 tools/fetch_assets.py                 # downloads into assets/materials-src, writes assets/materials
    python3 tools/fetch_assets.py --downloads DIR --out DIR --jobs 6
"""
import argparse
import hashlib
import multiprocessing
import os
import subprocess
import sys
import urllib.request

import numpy as np
from PIL import Image

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_figures import qoi_encode  # noqa: E402

SOURCE = "https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/{id}/{id}_{map}_2k.jpg"
PAGE = "https://polyhaven.com/a/{id}"
MAPS = ("diff", "nor_gl", "arm")
SIZE = 2048

# Name used by the game, Poly Haven asset, metres one repetition covers (from Poly Haven's own scale).
MATERIALS = [
    ("concrete", "concrete_wall_007", 2.16),
    ("concrete_bands", "concrete_slab_wall", 2.30),
    ("brick", "red_brick", 1.40),
    ("brick_factory", "factory_brick", 1.50),
    ("stone", "granular_concrete", 2.40),
    ("asphalt", "asphalt_07", 2.50),
    ("paver", "concrete_pavers_02", 2.00),
    ("cladding", "metal_plate_02", 2.00),
    ("gravel", "gravel_floor_02", 2.00),
    ("granite", "granite_tile", 2.30),
    ("cobble", "cobblestone_floor_08", 2.00),
    ("setts", "square_cobblestone", 2.00),
    ("plaster", "white_plaster_02", 1.00),
    ("clay", "clay_plaster", 2.00),
    ("wood", "weathered_brown_planks", 1.80),
    ("wood_old", "old_planks_02", 2.00),
    ("roof_tiles", "clay_roof_tiles_02", 2.50),
    ("roof_slates", "roof_slates_03", 3.00),
    ("thatch", "reed_roof_04", 2.50),
    ("dirt", "dry_mud_field_001", 3.00),
    ("mud", "brown_mud_dry", 1.30),
    ("stone_blocks", "sandstone_blocks_08", 3.00),
    ("rust", "rusty_metal_04", 2.00),
    ("corrugated", "corrugated_iron_02", 2.70),
]

SHA256 = {
    "granular_concrete_diff_2k.jpg": "37b70522207aff7a3ca7c70118b80ecc2d07a9fee983c2d544c5838e5fe8c8f5",
    "granular_concrete_nor_gl_2k.jpg": "56308c513a2aaebf532a01afcc7e9c0a5a0760b76a45ca2b6706215616a1ebd4",
    "granular_concrete_arm_2k.jpg": "5b28835f860e7532195ed03c05c55b9538bc572e1e095dc8500d95439162f247",
    "concrete_wall_007_diff_2k.jpg": "6399f39d4937d07b41a10f592eef5b4c955810545b889c0ba808fae77e394de4",
    "concrete_wall_007_nor_gl_2k.jpg": "5ac45b016bcb9bac58c82b5c81bd4b2d49e14cb704795e6cc6b0e82a2db42969",
    "concrete_wall_007_arm_2k.jpg": "e821fb48a8a1f31fbee196ef8c7a6a67957fd71f77422391d59b7ae436660341",
    "concrete_slab_wall_diff_2k.jpg": "e1f016d41ef843d2cb2d393a3102aa6192f3abece1b38a5e34b8ab8d88bf88c6",
    "concrete_slab_wall_nor_gl_2k.jpg": "1d72d4f36e570a742935e1db0bdb58420a59ce3d9e566be1b70c17efa84f8bb8",
    "concrete_slab_wall_arm_2k.jpg": "f4fef1eae22a0727ad9c6eaec5e412df7224e133cc955536226768deb79ef532",
    "red_brick_diff_2k.jpg": "a1ae5ba7e63026971ceaf68ebbcf8982d9c2dadde1c99996c49b8ac1160af995",
    "red_brick_nor_gl_2k.jpg": "dd2ce5b5c42f04f02fce555d53eae42503733a0a42e76ae9a18bfb9d0680da5b",
    "red_brick_arm_2k.jpg": "2e732048bffd98207d6f35d37390a84c06ca9a16d086d0cea3fd7bc7cb80ec28",
    "factory_brick_diff_2k.jpg": "6ff9f4696b75de41972a80d2d73a318bc131e84512e0f4b6b0903dd69312e8e3",
    "factory_brick_nor_gl_2k.jpg": "940b583a6b44f2be46c235f5b1aa15bcbe9ee98208cb46e6025b18d0b3b41cee",
    "factory_brick_arm_2k.jpg": "909b08c0fc72fa21848f54229940eca38405dcb41452920b7492b5224192760a",
    "asphalt_07_diff_2k.jpg": "e2180601bd8acc314f2b462904676d65a912f70650b7f35f61f460dfddc7cf6e",
    "asphalt_07_nor_gl_2k.jpg": "0a440de339fa2d8c29b43cc2146fb96a194908de4bdd51319be19c66f966527b",
    "asphalt_07_arm_2k.jpg": "32bceb7ad4d761b48dfad0de678cb95bc8df0b4caa0acecb5be2bb6ddf4cd807",
    "concrete_pavers_02_diff_2k.jpg": "93af9cd2a29479488a9cd3c65ced422cc43c7e15f3ea248620ccb3ddeaa5f126",
    "concrete_pavers_02_nor_gl_2k.jpg": "6439dc11b0c660fe6ef683c97fe450d08f06889543294cd2c6ef2cb1663f49fd",
    "concrete_pavers_02_arm_2k.jpg": "704277c49605d5a9a7ea2340fc6dffdbdde70fc840abe22f8a4ae9f8c14b7c77",
    "metal_plate_02_diff_2k.jpg": "2bf77bbcf18c862bf1e1501d1953ce9d511e80df6305b46e2f38b788bd37b581",
    "metal_plate_02_nor_gl_2k.jpg": "1da6ddb0f455d53636754b3b629942e6aec2f77fafaf6a53cee102ec107854c1",
    "metal_plate_02_arm_2k.jpg": "7224eb8f7563ba0822fc882dff8d287049929a5cb17299f08004b1a3c3fe9e55",
    "gravel_floor_02_diff_2k.jpg": "27c8953655dd2f289106106bb2c2c4845f77152bf1621b3d7091bd43b5083ffc",
    "gravel_floor_02_nor_gl_2k.jpg": "90f2f22016142f5ad725f8fc5540d8c9ad347db233b7540e2ab33f25ba9298e4",
    "gravel_floor_02_arm_2k.jpg": "8c02781ee25054fc83303e45a4bc8e1b1fdf024a4a980dc93e071f27fc3bbe22",
    "granite_tile_diff_2k.jpg": "758f9b1cdce11bc6f6a805cdea18fb789639befe40608020ab6087c5c1cba1e5",
    "granite_tile_nor_gl_2k.jpg": "53a80f10b8a8b38ac6551e4a838d1ef77602e74858dfb2364f96be5450c3bc11",
    "granite_tile_arm_2k.jpg": "d3f326fdddbc57341c15bb7f3dbb93a851d5625709b9aecf70f490c66618f23b",
    "cobblestone_floor_08_diff_2k.jpg": "9aaf7db7f660f03d0c5c129c11e83caa828fb8bca63f8cd5154d450ffc4c340f",
    "cobblestone_floor_08_nor_gl_2k.jpg": "42dd5fc2da4a858f9c076c9ac5002857a1c064f8f4c4ffb12fafecffb84e96cc",
    "cobblestone_floor_08_arm_2k.jpg": "c963cb6e73960e0a0562a2650d13fc6a259ef57e85945ed3b47d502697df4c03",
    "square_cobblestone_diff_2k.jpg": "a6c5e0e7c4218ec10ddf9c7eb16709ab9e6ceafdf1ae5b917fd9129f80816ed4",
    "square_cobblestone_nor_gl_2k.jpg": "fe0754946e6df5aec23a4d3ec76edfee01b608c6c7777fca97160f2575764885",
    "square_cobblestone_arm_2k.jpg": "3e2cba8752467042c6701df13ac852f13827c7d9998705c48f463e09ddc3997d",
    "white_plaster_02_diff_2k.jpg": "0ca5245ba70777d3e41ff4566c9f8d363855461891802c55cb7dc0f6f85f084e",
    "white_plaster_02_nor_gl_2k.jpg": "083579b03a8f31ec1886512e5972f3b893610bf26a2098f97910e0f46745cdc9",
    "white_plaster_02_arm_2k.jpg": "acdb65bfabb3613812bdad9156021400e518bdf4998c011921ce43695a5e24d4",
    "clay_plaster_diff_2k.jpg": "e7ed1892b319d8a1ddb8b95242cc8b9d627bd2a558ec107da174a463f3dbc561",
    "clay_plaster_nor_gl_2k.jpg": "126f8d299022ed26fa70e0fa213d2b34db58e1f9aced1ee571902b575dced754",
    "clay_plaster_arm_2k.jpg": "bd9e6161c2ec8af153a9102587da07bd034d34a16ea30c105d809d1876f8e487",
    "weathered_brown_planks_diff_2k.jpg": "070ebc4c56a6729ca73a791f7cd3bab7670eb03bfa9ac0218864a554228bcc30",
    "weathered_brown_planks_nor_gl_2k.jpg": "1c4882afd62de8da66b6e0730894e1a08db1e0cdd2370bd8bce77a6935d8812b",
    "weathered_brown_planks_arm_2k.jpg": "61fbdcbd05b7fd66f11f691833dbca6fe458038e97695cfd4b8a96c4e0425311",
    "old_planks_02_diff_2k.jpg": "04191d71093db79b378b6b16d0f7c51560294cfd8b7c15d20456d154eb5811d7",
    "old_planks_02_nor_gl_2k.jpg": "4a18fab38628fa7a800f3d3f6aa29bdaea4c01711738718ec6286fb392a1aa1f",
    "old_planks_02_arm_2k.jpg": "5317488c3aad25c3439ceb5a39c9626e33116fe6648bad53db11d871b7499efc",
    "clay_roof_tiles_02_diff_2k.jpg": "570e1878985993bf81433d785b4fa2d4ab9f6d32447706193089b11ff0851731",
    "clay_roof_tiles_02_nor_gl_2k.jpg": "762e2f18ba063fe3c587955be9f8a0a6e8e75cee4057e188970d1ec70a880194",
    "clay_roof_tiles_02_arm_2k.jpg": "8e7cb954ebff60591bb19fb950f6e85727793caca16077bc2b42222e050efbb7",
    "roof_slates_03_diff_2k.jpg": "955eb467fc609e4509c2354f0b88755ffa137dac352b651efed95026f4a6aa5c",
    "roof_slates_03_nor_gl_2k.jpg": "f797ad9756e6584736831cf07f79872440a6a4811c80f9bcedd3b20b05c7596d",
    "roof_slates_03_arm_2k.jpg": "d3bae518a1eb1473dc1d6636a5c9c9358e3869739de6d50453ddd9de18a98023",
    "reed_roof_04_diff_2k.jpg": "1dca21bfddcce2c594619ffe1ce77c44530d43caebbb19a914db72a51f11a85e",
    "reed_roof_04_nor_gl_2k.jpg": "dfdeb50539e722fe1c870211cda02b94f142dc7d954cb158c0f831438ce6f507",
    "reed_roof_04_arm_2k.jpg": "7463f621909767e2769840a11ae5d9e5cf66fcb430a2fc18de4c6c56e22e8935",
    "dry_mud_field_001_diff_2k.jpg": "5e4cf51f8ce858a04e19228dc6e1f4956a47e0ee92efa684bd0079e326715b4c",
    "dry_mud_field_001_nor_gl_2k.jpg": "2aa8f6415e900a1b5c5e0b8b75eed0f51013902d5511220dcc6e9b45e70239a4",
    "dry_mud_field_001_arm_2k.jpg": "d6ae57ea39da3de05597f7f7864fbc36e2d24fe6368ddca4d375cb34e26b8f72",
    "brown_mud_dry_diff_2k.jpg": "5f567f61a7e139101441a1209e9c174a4f92dce489b28bb168f6bfd0ca07e411",
    "brown_mud_dry_nor_gl_2k.jpg": "b2cc46b8497f1c4a1e9cd51883175b1ae1c4eb8862c553573efb41ca0a4088bc",
    "brown_mud_dry_arm_2k.jpg": "ad7a0128cb0adb06116802b502f9bb47f6e231efb571cbc9331db76327eabac3",
    "sandstone_blocks_08_diff_2k.jpg": "da2f453c7c3683f5b01ca8b365ccf81ebce488afab7661adecd83208fc9aec97",
    "sandstone_blocks_08_nor_gl_2k.jpg": "735f205de2d44f2e7edddf22d6b7dca5cd2ace000f3f637546302508dd9616c2",
    "sandstone_blocks_08_arm_2k.jpg": "f5a4d91d5676d6f0f09ed1cf38f28c232749b92abd4e35d417fc4789451e40bb",
    "rusty_metal_04_diff_2k.jpg": "dc17baa7c113af0a8db59a7166dbebd1d8bc842e69b1f07b89d9e90531ebbd22",
    "rusty_metal_04_nor_gl_2k.jpg": "b230568d198778afbf3d104d2951e2e2306ddb276bc1ed2f441b9040c58af537",
    "rusty_metal_04_arm_2k.jpg": "ac62465ccd41994d31fc5b6f0c1651a1e9cdd2d80ec32e3bb0cc3b4fe22f3caa",
    "corrugated_iron_02_diff_2k.jpg": "1bd2b9900e066d7e6cbacc5093aa4204db71c1bbe13b42a3d8ad23d04fa8075a",
    "corrugated_iron_02_nor_gl_2k.jpg": "a7972360f64fb44beee57750b0ad6bee1f3b64268cd9f649b5e92e1de4de0632",
    "corrugated_iron_02_arm_2k.jpg": "80ae7f8b9ff7521898049cb79b7cfb82a0bb95bf0cba312ffe1d0e5760f45dcb",
}


def file_name(asset, which):
    return f"{asset}_{which}_2k.jpg"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(asset, which, folder, print_hashes):
    name = file_name(asset, which)
    path = os.path.join(folder, name)
    if not os.path.exists(path):
        url = SOURCE.format(id=asset, map=which)
        print("downloading", url, flush=True)
        request = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-assets/1.0"})
        with urllib.request.urlopen(request, timeout=120) as reply, open(path + ".part", "wb") as out:
            while block := reply.read(1 << 20):
                out.write(block)
        os.replace(path + ".part", path)
    digest = sha256(path)
    if print_hashes:
        print(f'    "{name}": "{digest}",')
    elif SHA256.get(name) != digest:
        raise SystemExit(f"{path}: SHA-256 {digest} is not the expected one; delete the file to fetch it again")
    return path


def load(path, mode):
    picture = Image.open(path).convert(mode)
    if picture.size != (SIZE, SIZE):
        picture = picture.resize((SIZE, SIZE), Image.LANCZOS)
    return np.asarray(picture, dtype=np.uint8)


def convert(job):
    name, paths, out = job
    colour, normal, arm = load(paths["diff"], "RGB"), load(paths["nor_gl"], "RGB"), load(paths["arm"], "RGB")
    albedo = np.dstack([colour, arm[:, :, 1]])                              # alpha = roughness
    bump = np.dstack([normal[:, :, 0], normal[:, :, 1], arm[:, :, 0], np.full(arm.shape[:2], 255, np.uint8)])
    for suffix, pixels in (("albedo", albedo), ("normal", bump)):
        with open(os.path.join(out, f"{name}_{suffix}.qoi"), "wb") as f:
            f.write(qoi_encode(np.ascontiguousarray(pixels)))
    return name


def precompile(root):
    """Runs the game once with --precompile, if it is built; a failure (no display...) only costs the
    first start of the game the time it would have taken here."""
    for program in (os.path.join(root, "build", "wormhole"), os.path.join(root, "wormhole.exe"), os.path.join(root, "build", "wormhole.exe")):
        if os.path.isfile(program):
            print("preparing the textures for the graphics card:", program, "--precompile", flush=True)
            try:
                subprocess.run([program, "--precompile"], check=True)
            except (OSError, subprocess.CalledProcessError) as e:
                print("could not (", e, "): the game will do it at its first start", flush=True)
            return
    print("the game is not built yet: it will prepare the textures at its first start", flush=True)


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--downloads", default=os.path.join(root, "assets", "materials-src"), help="where the downloaded files are kept")
    parser.add_argument("--out", default=os.path.join(root, "assets", "materials"), help="where the converted materials go")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1, help="conversions run at the same time")
    parser.add_argument("--print-hashes", action="store_true", help="print the SHA-256 of the files instead of checking them")
    parser.add_argument("--no-precompile", action="store_true", help="do not run the game to prepare the textures for the graphics card")
    args = parser.parse_args()
    os.makedirs(args.downloads, exist_ok=True)
    os.makedirs(args.out, exist_ok=True)

    jobs = []
    for name, asset, _ in MATERIALS:
        paths = {which: download(asset, which, args.downloads, args.print_hashes) for which in MAPS}
        jobs.append((name, paths, args.out))
    if args.print_hashes:
        return
    with multiprocessing.Pool(max(1, args.jobs)) as pool:
        for name in pool.imap_unordered(convert, jobs):
            print("converted", name, flush=True)
    with open(os.path.join(args.out, "materials.txt"), "w") as f:
        f.write("# name, metres covered by one repetition, source (CC0 1.0). Written by tools/fetch_assets.py.\n")
        for name, asset, metres in MATERIALS:
            f.write(f"{name} {metres:.3f} {PAGE.format(id=asset)}\n")
    total = sum(os.path.getsize(os.path.join(args.out, n)) for n in os.listdir(args.out))
    print(f"{len(MATERIALS)} materials in {args.out}, {total / 1e6:.0f} MB")
    if not args.no_precompile and os.path.abspath(args.out) == os.path.join(root, "assets", "materials"):
        precompile(root)


if __name__ == "__main__":
    main()
