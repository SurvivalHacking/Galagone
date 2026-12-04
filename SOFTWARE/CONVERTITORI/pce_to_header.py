#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# --- ancoraggio alla RADICE DEL PROGETTO (inserito 2026-07-19) ---------------
# Questo script usa percorsi relativi (immagini sorgente, "DA COPIARE SU SD/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' non troverebbe le immagini e scriverebbe gli output nella sottocartella.
# Ci si sposta sulla cartella che contiene GALAGONE.ino, cosi' il
# comportamento e' identico da qualunque delle due posizioni.
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
"""
pce_to_header.py  -  Converte una ROM HuCard PC Engine (.pce) in header C per CABINATONE.

Uso:
    python pce_to_header.py "R-Type (USA).pce"            -> rtype_usa_rom.h  (nome auto)
    python pce_to_header.py in.pce  out.h  nome_array

- Rimuove l'eventuale header da 512 byte (quando size % 1024 == 512), come fa il core pce-go.
- Emette:  const uint8_t <nome>_rom[] = {...};   const unsigned <nome>_rom_len = N;
- L'array e' const (finisce in flash su ESP32). La colla lo COPIA in PSRAM prima di LoadCard(),
  perche' alcuni mapper scrivono in-place sulla ROM.
"""
import sys, os, re

def sanitize(name):
    base = os.path.splitext(os.path.basename(name))[0]
    s = re.sub(r'[^0-9a-zA-Z]+', '_', base).strip('_').lower()
    if s and s[0].isdigit():
        s = 'g_' + s
    return s or 'rom'

def main():
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    inp = sys.argv[1]
    name = sys.argv[3] if len(sys.argv) > 3 else sanitize(inp)
    out = sys.argv[2] if len(sys.argv) > 2 else name + '_rom.h'

    data = open(inp, 'rb').read()
    orig = len(data)
    offset = 0
    if len(data) % 1024 == 512:          # header da 512 byte -> strippalo
        offset = 512
        data = data[512:]
    n = len(data)

    guard = 'CABINATONE_' + name.upper() + '_ROM_H'
    with open(out, 'w') as f:
        f.write('// Generato da pce_to_header.py — NON modificare a mano\n')
        f.write('// sorgente: %s  (%d byte, header strip=%d, payload=%d byte = %d KB)\n'
                % (os.path.basename(inp), orig, offset, n, n // 1024))
        f.write('#ifndef %s\n#define %s\n#include <stdint.h>\n\n' % (guard, guard))
        f.write('const unsigned %s_rom_len = %dU;\n' % (name, n))
        f.write('const uint8_t %s_rom[] = {\n' % name)
        for i in range(0, n, 16):
            row = data[i:i+16]
            f.write('  ' + ','.join('0x%02x' % b for b in row) + ',\n')
        f.write('};\n\n#endif // %s\n' % guard)

    print('OK: %s  ->  %s' % (inp, out))
    print('   payload: %d byte (%d KB), header strip: %d, array: %s_rom' % (n, n // 1024, offset, name))

if __name__ == '__main__':
    main()
