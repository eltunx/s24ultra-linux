#!/usr/bin/env python3
"""Materialize the recovered source trees and optionally run the recorded Meson configurations."""
import argparse,json,subprocess as sp,shutil
from pathlib import Path
ap=argparse.ArgumentParser()
ap.add_argument('destination',type=Path)
ap.add_argument('--compile',action='store_true')
args=ap.parse_args()
out=args.destination.resolve()
out.mkdir()
base=Path(__file__).resolve().parent
meta=json.loads((base/'sources.json').read_text())
def unpack(key,path):
 path.mkdir(exist_ok=True)
 sp.run(['tar','-xzf',base/(key+'.tar.gz'),'-C',path],check=True)
for name,subs in {'phosh':['gvc','libcall-ui'],'phosh-mobile-settings':['gvc'],'gnome-control-center':['gvc','blueprint-compiler','libgxdp']}.items():
 path=out/name
 unpack(name,path)
 if name=='phosh':shutil.copyfile(base/'libphosh-abi.dump',path/'src/libphosh-abi.dump')
 sp.run(['git','apply',base/(name+'.patch')],cwd=path,check=True)
 for sub in subs:unpack(sub,path/'subprojects'/sub)
 if args.compile:
  opts=['-D'+k+'='+v for k,v in meta[name]['options'].items()]
  sp.run(['meson','setup','build','--wrap-mode=nodownload',*opts],cwd=path,check=True)
  sp.run(['meson','compile','-C','build'],cwd=path,check=True)
