"""Sets the 3D models of a board's footprints without moving anything, so model changes don't need a new placement
and route (run with KiCad's python):
- project footprints (console.pretty) get the models of their library copies;
- library footprints listed in OVERRIDES get a model from the project's console.3dshapes instead.
   refresh_models.py BOARD PRETTY_DIR"""
import sys
import pcbnew

# KiCad's own footprints whose 3D model KiCad doesn't ship: footprint name -> (model path, offset mm)
OVERRIDES = {
    'Jack_3.5mm_CUI_SJ1-3513N_Horizontal':
        ('${KIPRJMOD}/console.3dshapes/Jack_3.5mm_CUI_SJ1-3513N_Horizontal.wrl', (0, 0, 0)),
}

board_path, pretty = sys.argv[1:3]
board = pcbnew.LoadBoard(board_path)
n = 0
for f in board.GetFootprints():
    fpid = f.GetFPID()
    name = fpid.GetLibItemName().wx_str()
    if fpid.GetLibNickname().wx_str() == 'console':
        lib = pcbnew.FootprintLoad(pretty, name)
        if lib is None:
            continue
        models = list(lib.Models())
    elif name in OVERRIDES:
        path, offset = OVERRIDES[name]
        m = pcbnew.FP_3DMODEL()
        m.m_Filename = path
        m.m_Offset = pcbnew.VECTOR3D(*offset)
        models = [m]
    else:
        continue
    f.Models().clear()
    for m in models:
        f.Models().push_back(m)
    n += 1
board.Save(board_path)
print('updated models on', n, 'footprints')
