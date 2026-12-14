import ctypes
from pathlib import Path
import numpy as np
import os

KERNEL=None

def preload():
    global KERNEL
    lib = "row_refine.dll" if os.name=="nt" else "row_refine.so"
    KERNEL=ctypes.CDLL(str(Path(__file__).resolve().parent/'bin'/lib)).row_refine
    KERNEL.argtypes=[ctypes.c_void_p]*16
    KERNEL.restype=None

def refine(d,p,c,params):
    """Exchange or insert single-row cells while holding multi-row cells fixed."""
    m=d['metadata']
    a=d['arrays']
    rows=m['rows']
    ch=c['channel_table']
    z=d['compact_directory']
    et=np.load(z/'edge_types.npy')
    esp=np.load(z/'edge_spacing.npy')
    orientation=np.zeros(rows,np.int32)
    for code,name in enumerate(('N','FS','FN','S')):
        orientation[d['row_orientations']==name]=code
    current=p.copy()
    pins,fixed,terminals=d['pin_rects'],d['pin_fixed'],d['terminals']
    sizes=np.array([len(p),len(a['templates']),rows,len(ch),len(esp),*m['origin'],m['pitch_dbu'],m['row_height_dbu'],len(pins),len(fixed),len(terminals)],np.int64)
    limit=m['maximum_movement_rows']
    cfg=np.array([limit if limit>=0 else rows,m['utilization'],*params],np.float64)
    output=np.zeros(32,np.float64)
    inputs=[sizes,a['cell_index'],a['templates'],a['original_xy'],current,ch,a['row_pg'],orientation,d['template_symmetry_flags'],et,esp,pins,fixed,terminals,cfg,output]
    if KERNEL is None:
        preload()
    KERNEL(*(v.ctypes.data for v in inputs))
    return current,output
