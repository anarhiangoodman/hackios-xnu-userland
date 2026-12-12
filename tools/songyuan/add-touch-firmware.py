#!/usr/bin/env python3
"""Add the verified songyuan FocalTech PRAM to a copied RAM helper, without device access."""
import argparse,hashlib,json,shutil,subprocess
from pathlib import Path
SIZE=153276
DIGEST='82b0644bd7e79a055c0e8895040cf9784ce45305d8500149ff24aab167acb375'
NAME='focaltech_ts_fw_songyuan.bin'
def sha(path):
 h=hashlib.sha256()
 with path.open('rb') as f:
  for chunk in iter(lambda:f.read(1<<20),b''):h.update(chunk)
 return h.hexdigest()
def build(source,firmware,out):
 if firmware.stat().st_size!=SIZE or sha(firmware)!=DIGEST:raise ValueError('not the verified stock songyuan PRAM firmware')
 if out.exists():raise ValueError('choose a new output directory')
 meta=json.loads((source/'manifest.json').read_text())
 if meta['persistent_data'] or meta['root_rewritten']:raise ValueError('requires RAM-only boot/helper source')
 for name in ['boot.apfs','helper.apfs']:
  if sha(source/name)!=meta['artifacts'][name]['sha256']:raise ValueError('source image digest changed')
 out.mkdir(parents=True);shutil.copytree(source/'helper',out/'helper');shutil.copy2(source/'boot.apfs',out/'boot.apfs')
 dest=out/'helper/fw';dest.mkdir(exist_ok=True);shutil.copy2(firmware,dest/NAME)
 userland=Path(__file__).resolve().parents[2]
 subprocess.run(['python3',userland/'tools/apfs/mkapfs.py','-z','--plain','fw','-o',out/'helper.apfs','Songyuan='+str(out/'helper')],check=True)
 image=out/'helper.apfs'
 if image.stat().st_size>32<<20:raise ValueError('helper exceeds RAM image budget')
 meta['artifacts']['helper.apfs']={'bytes':image.stat().st_size,'sha256':sha(image)}
 meta['touch']={'family':'FocalTech','ic':'0x5883','firmware':NAME,'bytes':SIZE,'sha256':DIGEST,'hardware_verified_this_revision':False}
 (out/'manifest.json').write_text(json.dumps(meta,indent=2)+'\n')
if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__)
 for key in ['source','firmware','out']:p.add_argument('--'+key,type=Path,required=True)
 a=p.parse_args();build(a.source,a.firmware,a.out)
