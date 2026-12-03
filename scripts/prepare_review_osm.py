"""Clip local PBF highway ways through GDAL for scripts/road_review.py.

Requires an existing ogr2ogr executable; no package installation or downloads.
Do not use a PBF source spatial filter: it can discard nodes needed by ways.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from road_review import digest, read_json, save, validate_policy


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input',required=True,type=Path)
    parser.add_argument('--ogr2ogr',required=True,type=Path)
    parser.add_argument('--policy',required=True,type=Path)
    parser.add_argument('--provenance',required=True,type=Path)
    parser.add_argument('--output-dir',required=True,type=Path)
    parser.add_argument('--proj-data',type=Path)
    parser.add_argument('--gdal-data',type=Path)
    args=parser.parse_args()
    try:
        policy=read_json(args.policy);validate_policy(policy)
        provenance=read_json(args.provenance)
        if provenance.get('coverageWsen')!=policy['coverage']:
            raise ValueError('Provenance and policy disagree on scope')
        source=args.input.resolve(strict=True);exe=args.ogr2ogr.resolve(strict=True)
        before=digest(source)
        out=args.output_dir.resolve();out.mkdir(parents=True,exist_ok=False)
        environment=os.environ.copy()
        environment['PATH']=str(exe.parent)+os.pathsep+environment.get('PATH','')
        environment['CPL_TMPDIR']=str(out)
        if args.proj_data:environment['PROJ_DATA']=str(args.proj_data.resolve(strict=True))
        if args.gdal_data:environment['GDAL_DATA']=str(args.gdal_data.resolve(strict=True))
        command=[str(exe),'-f','GeoJSON',str(out/'osm-raw.geojson'),str(source),
                 '-sql','SELECT osm_id,name,highway,other_tags FROM lines WHERE highway IS NOT NULL',
                 '-oo','TAGS_FORMAT=JSON','-clipsrc',*[str(v) for v in policy['coverage']],'-lco','RFC7946=YES']
        result=subprocess.run(command,env=environment,capture_output=True,timeout=600,check=False)
        (out/'conversion.stdout.log').write_bytes(result.stdout)
        (out/'conversion.stderr.log').write_bytes(result.stderr)
        if result.returncode:raise ValueError('GDAL conversion failed; inspect conversion.stderr.log')
        data=read_json(out/'osm-raw.geojson')
        for feature in data['features']:
            props=feature['properties'];other=props.get('other_tags')
            tags=json.loads(other) if isinstance(other,str) and other else other or {}
            if not isinstance(tags,dict):raise ValueError('Unexpected OSM tags encoding')
            for key in ('ref','alt_name','official_name','short_name','bridge','tunnel','layer','access'):
                props[key]=tags.get(key)
            props.pop('other_tags',None)
        if digest(source)!=before:raise ValueError('PBF changed during conversion')
        save(out/'osm-roads.geojson',data)
        provenance.update(osmSource=str(source),osmPbfSha256=before,
                          osmConversionCommand=command,osmClippedFeatures=len(data['features']),
                          osmGeojsonSha256=digest(out/'osm-roads.geojson'))
        save(out/'provenance.json',provenance)
        print(json.dumps({'output':str(out),'osmClippedFeatures':len(data['features'])},ensure_ascii=False))
        return 0
    except (OSError,ValueError,KeyError,subprocess.TimeoutExpired) as error:
        print(f'Preparation failed: {error}',file=sys.stderr);return 1


if __name__=='__main__':sys.exit(main())
