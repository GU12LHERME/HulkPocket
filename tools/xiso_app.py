#!/usr/bin/env python3
"""Extrator simples de imagens de Xbox original (XISO e ISO completa XGD1/XGD2/XGD3).

Uso:
  python tools/xiso_app.py                      # janela (tkinter)
  python tools/xiso_app.py IMAGEM.iso PASTA     # linha de comando

Extrai somente imagens suas, localmente. A pasta de destino deve ser nova; a
extracao vai para uma pasta temporaria ao lado e so e renomeada no final, de
modo que uma falha ou cancelamento nao deixa arquivos parciais. Nomes com
"..", separadores ou caracteres de controle, extents fora da imagem, arvores
ciclicas e entradas duplicadas sao recusados.
"""
import argparse, os, shutil, struct, sys, tempfile, threading
from pathlib import Path

MAGIC = b"MICROSOFT*XBOX*MEDIA"
SECTOR = 2048
# Offsets da particao de jogo: XISO (0), XGD2, XGD3 e XGD1, como em extract-xiso/xdvdfs.
PARTITIONS = {0: "XISO", 0x0FD90000: "XGD2", 0x02080000: "XGD3", 0x18300000: "XGD1"}
MAX_ENTRIES, MAX_DEPTH, MAX_DIR = 200_000, 64, 16 * 1024 * 1024


class Cancelled(Exception):
    pass


def scan(f, length):
    """Returns (layout, dirs, files[(path, offset, size)], total) after validating the tree."""
    def read(offset, count):
        if offset < 0 or count < 0 or offset + count > length:
            raise ValueError("Extent fora da imagem")
        f.seek(offset); data = f.read(count)
        if len(data) != count:
            raise ValueError("Imagem truncada")
        return data

    for base, layout in PARTITIONS.items():
        if base + 33 * SECTOR <= length and read(base + 32 * SECTOR, 20) == MAGIC:
            break
    else:
        raise ValueError("Nao e uma imagem de Xbox (XISO/XGD1/XGD2/XGD3)")
    header = read(base + 32 * SECTOR, SECTOR)
    root_sector, root_size = struct.unpack_from("<II", header, 20)
    dirs, files, seen_dirs = [], [], set()
    state = {"entries": 0, "total": 0}

    def walk(sector, size, rel, depth):
        if depth > MAX_DEPTH or size > MAX_DIR:
            raise ValueError("Limite de diretorios excedido")
        if not size:
            return
        if (sector, size) in seen_dirs:
            raise ValueError("Diretorio repetido (arvore ciclica)")
        seen_dirs.add((sector, size))
        table = read(base + sector * SECTOR, size)
        pending, seen, names = [0], set(), set()
        while pending:
            off = pending.pop()
            if off in seen or off + 14 > size:
                raise ValueError("Arvore de diretorio invalida")
            seen.add(off)
            left, right, start, count, flags, n = struct.unpack_from("<HHIIBB", table, off)
            if left == 0xFFFF:  # preenchimento de setor, nao e entrada
                continue
            if not n or off + 14 + n > size:
                raise ValueError("Nome de entrada invalido")
            name = table[off + 14:off + 14 + n].decode("latin-1")
            if name in (".", "..") or any(c in name for c in '/\\:*?"<>|\0') or any(ord(c) < 32 for c in name) \
                    or name != name.rstrip(" ."):
                raise ValueError(f"Caminho inseguro na imagem: {name!r}")
            if name.casefold() in names:
                raise ValueError(f"Entrada duplicada: {name}")
            names.add(name.casefold())
            state["entries"] += 1
            if state["entries"] > MAX_ENTRIES:
                raise ValueError("Limite de entradas excedido")
            path = rel / name
            if base + start * SECTOR + count > length:
                raise ValueError("Extent fora da imagem")
            if flags & 0x10:
                dirs.append(path); walk(start, count, path, depth + 1)
            else:
                state["total"] += count
                if state["total"] > length:
                    raise ValueError("Arquivos excedem o tamanho da imagem")
                files.append((path, base + start * SECTOR, count))
            pending.extend(x * 4 for x in (left, right) if x)

    if root_size < 14:
        raise ValueError("Diretorio raiz invalido")
    walk(root_sector, root_size, Path(), 0)
    return layout, dirs, files, state["total"]


def extract(image, dest, progress=None, cancel=None):
    """Extracts image into a new directory dest. progress(done_bytes, total_bytes, name)."""
    image = Path(image).expanduser().resolve(strict=True)
    dest = Path(dest).expanduser()
    if dest.exists() or dest.is_symlink():
        raise FileExistsError(f"Destino ja existe: {dest}")
    dest = dest.resolve()
    if dest == image.parent or image.is_relative_to(dest):
        raise ValueError("O destino nao pode conter a imagem")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with image.open("rb") as f:
        length = f.seek(0, 2)
        layout, dirs, files, total = scan(f, length)
        if shutil.disk_usage(dest.parent).free < total + 64 * 1024 * 1024:
            raise OSError("Espaco livre insuficiente no destino")
        stage = Path(tempfile.mkdtemp(prefix=".xiso-", dir=dest.parent))
        try:
            for d in dirs:
                (stage / d).mkdir(parents=True, exist_ok=True)
            done = 0
            for path, offset, count in files:
                f.seek(offset)
                with (stage / path).open("xb") as out:
                    left = count
                    while left:
                        if cancel and cancel.is_set():
                            raise Cancelled()
                        chunk = f.read(min(left, 4 * 1024 * 1024))
                        if not chunk:
                            raise ValueError("Imagem truncada")
                        out.write(chunk); left -= len(chunk); done += len(chunk)
                        if progress:
                            progress(done, total, str(path))
            if dest.exists() or dest.is_symlink():
                raise FileExistsError(f"Destino ja existe: {dest}")
            stage.rename(dest)
        finally:
            if stage.exists():
                shutil.rmtree(stage)
    return layout, len(files), total


def gui():
    import queue, tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk(); root.title("Extrator XISO / ISO de Xbox"); root.resizable(False, False)
    image, out = tk.StringVar(), tk.StringVar()
    status = tk.StringVar(value="Escolha a imagem e a pasta de destino.")
    events, cancel = queue.Queue(), threading.Event()

    def pick_image():
        p = filedialog.askopenfilename(title="Imagem do Xbox", filetypes=[("Imagens Xbox", "*.iso *.xiso"), ("Todos", "*.*")])
        if p:
            image.set(p)
            if not out.get():
                out.set(str(Path(p).with_suffix("")))

    def pick_out():
        p = filedialog.askdirectory(title="Pasta onde criar a extracao")
        if p:
            out.set(str(Path(p) / Path(image.get() or "jogo").stem))

    def run():
        cancel.clear(); start.config(state="disabled"); stop.config(state="normal")
        def work():
            try:
                r = extract(image.get(), out.get(), lambda d, t, n: events.put(("p", d, t, n)), cancel)
                events.put(("ok", r))
            except Cancelled:
                events.put(("err", "Cancelado. Nenhum arquivo parcial foi mantido."))
            except Exception as e:  # mostrado ao usuario, sem traceback
                events.put(("err", str(e) or type(e).__name__))
        threading.Thread(target=work, daemon=True).start()

    def poll():
        try:
            while True:
                ev = events.get_nowait()
                if ev[0] == "p":
                    _, d, t, n = ev
                    bar["value"] = 100 * d / t if t else 100
                    status.set(f"{d / 2**20:,.0f} / {t / 2**20:,.0f} MiB  {n}")
                else:
                    start.config(state="normal"); stop.config(state="disabled")
                    if ev[0] == "ok":
                        layout, n, total = ev[1]; bar["value"] = 100
                        status.set(f"Pronto: {n} arquivos, {total / 2**20:,.0f} MiB ({layout}).")
                        if messagebox.askyesno("Concluido", "Extracao concluida. Abrir a pasta?") and hasattr(os, "startfile"):
                            os.startfile(out.get())
                    else:
                        bar["value"] = 0; status.set(ev[1]); messagebox.showerror("Erro", ev[1])
        except queue.Empty:
            pass
        root.after(100, poll)

    pad = {"padx": 6, "pady": 4}
    tk.Label(root, text="Imagem (.iso/.xiso):").grid(row=0, column=0, sticky="w", **pad)
    tk.Entry(root, textvariable=image, width=60).grid(row=0, column=1, **pad)
    tk.Button(root, text="Procurar...", command=pick_image).grid(row=0, column=2, **pad)
    tk.Label(root, text="Destino (pasta nova):").grid(row=1, column=0, sticky="w", **pad)
    tk.Entry(root, textvariable=out, width=60).grid(row=1, column=1, **pad)
    tk.Button(root, text="Procurar...", command=pick_out).grid(row=1, column=2, **pad)
    bar = ttk.Progressbar(root, length=520, maximum=100); bar.grid(row=2, column=0, columnspan=3, **pad)
    tk.Label(root, textvariable=status, anchor="w", width=80).grid(row=3, column=0, columnspan=3, sticky="w", **pad)
    start = tk.Button(root, text="Extrair", width=12, command=run); start.grid(row=4, column=1, sticky="e", **pad)
    stop = tk.Button(root, text="Cancelar", width=12, state="disabled", command=cancel.set); stop.grid(row=4, column=2, **pad)
    poll(); root.mainloop()


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", nargs="?"); p.add_argument("destination", nargs="?")
    a = p.parse_args(argv)
    if not a.image:
        gui(); return 0
    if not a.destination:
        p.error("informe a pasta de destino")
    last = [-1]
    def show(done, total, _):
        pct = int(100 * done / total) if total else 100
        if pct != last[0]:
            last[0] = pct; print(f"\r{pct:3d}%", end="", flush=True)
    layout, n, total = extract(a.image, a.destination, show)
    print(f"\nPronto: {n} arquivos, {total} bytes ({layout}) em {Path(a.destination).resolve()}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as e:
        print(f"Erro: {e}", file=sys.stderr); sys.exit(1)
