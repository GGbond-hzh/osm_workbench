"""Road matching and human-label import invariants; synthetic geometry only."""
import copy
import csv
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

SPEC=importlib.util.spec_from_file_location('road_review',Path(__file__).resolve().parents[1]/'scripts/road_review.py')
review=importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(review)


class RoadReviewTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.policy=json.loads((Path(__file__).resolve().parents[1]/'data/sample/road-review/policy.json').read_text(encoding='utf-8'))
        self.policy.update(coverage=[114,30,114.01,30.01],samplePerStratum=2)
        self.osm=self.root/'osm.json';self.ref=self.root/'ref.json'
        self.pp=self.root/'policy.json';self.prov=self.root/'provenance.json'
        self.write(self.pp,self.policy)
        self.write(self.prov,{'coverageWsen':self.policy['coverage'],'referenceObservationDate':None})
        self.write(self.osm,self.collection([
            self.feature('osm',1,[[114,30.001],[114.005,30.001]]),
            self.feature('osm',2,[[114,30.003],[114.005,30.003]]),
            self.feature('osm',3,[[114,30.005],[114.005,30.005]],highway='footway')]))
        self.write(self.ref,self.collection([
            self.feature('reference',10,[[114,30.001],[114.005,30.001]]),
            self.feature('reference',11,[[114,30.0011],[114.005,30.0011]])]))
    def write(self,path,value):path.write_text(json.dumps(value,ensure_ascii=False),encoding='utf-8')
    def collection(self,features):return {'type':'FeatureCollection','features':features}
    def feature(self,side,ident,coords,**extra):
        props={'osm_id':str(ident),'highway':'primary','name':'测试路','ref':'G1'} if side=='osm' else {'ID':ident,'GB':430501,'NAME':'测试路','RN':'G1'}
        props.update(extra)
        return {'type':'Feature','properties':props,'geometry':{'type':'LineString','coordinates':coords}}
    def build(self,folder='bundle'):
        return review.build_bundle(self.osm,self.ref,self.pp,self.prov,self.root/folder)
    def rows(self):
        with (self.root/'bundle/review.csv').open(encoding='utf-8-sig',newline='') as f:return list(csv.DictReader(f))
    def save_rows(self,rows):review.csv_write(self.root/'decisions.csv',rows)
    def summarize(self,rows):
        self.save_rows(rows)
        return review.summarize(self.root/'bundle/bundle.json',self.root/'decisions.csv',self.root/'result')
    def label(self,row,position='unknown',name='correct'):
        row.update(position_status=position,name_status=name,reviewer='synthetic-test',
                   evidence_source='synthetic independently known fixture',reason='synthetic assertion',
                   matched_reference_id='reference:10',evidence_date='2026-11-22')
    def test_geometry_matches_same_road_and_keeps_ambiguity_pending(self):
        result=self.build()
        self.assertEqual(result['eligibleOsm'],2)
        self.assertEqual(result['excludedOsmByClass'],{'footway':1})
        one=next(c for c in result['candidates'] if c['osmId']=='osm:1')
        self.assertEqual(one['state'],'multiple-candidates')
        self.assertEqual(one['candidates'][0]['referenceId'],'reference:10')
        self.assertAlmostEqual(one['candidates'][0]['osmSupportPercent'],100)
        self.assertAlmostEqual(one['candidates'][0]['supportedMeanDistanceMeters'],0)
        self.assertTrue(all(r['position_status']=='pending' for r in result['sampleRows']))
    def test_no_candidate_and_crossing_are_not_automatically_errors(self):
        self.write(self.ref,self.collection([self.feature('reference',10,[[114.002,30],[114.002,30.01]])]))
        result=self.build()
        self.assertTrue(all(c['state']=='no-candidate' for c in result['candidates']))
        summary=self.summarize(self.rows())
        self.assertIsNone(summary['metrics']['position']['samplePassPercent'])
        self.assertFalse(summary['allReviewsCompleted'])
    def test_sampling_is_repeatable_under_input_reordering(self):
        first=self.build()
        data=json.loads(self.osm.read_text(encoding='utf-8'));data['features'].reverse();self.write(self.osm,data)
        second=self.build('second')
        self.assertEqual([{k:v for k,v in r.items() if k!='batch_id'} for r in first['sampleRows']],
                         [{k:v for k,v in r.items() if k!='batch_id'} for r in second['sampleRows']])
    def test_reviewed_metrics_exclude_unknown_and_pending(self):
        self.build();rows=self.rows()
        self.label(rows[0],name='correct');self.label(rows[1],name='incorrect')
        summary=self.summarize(rows)
        self.assertEqual(summary['metrics']['name']['samplePassPercent'],50)
        self.assertEqual(summary['metrics']['name']['decidableSamplePercent'],100)
        self.assertIsNone(summary['metrics']['position']['samplePassPercent'])
        self.assertFalse(summary['provinceInferenceSupported'])
        self.assertFalse(summary['independentlyAuditedTruth'])
        self.assertEqual(len(summary['decisions']),2)
        self.assertEqual(summary['reviewers'],['synthetic-test'])
        self.assertEqual(summary['decisions'][0]['evidence_source'],'synthetic independently known fixture')
        text=(self.root/'result/review-results.html').read_text(encoding='utf-8')
        self.assertIn('逐条结论与证据',text)
        self.assertIn('synthetic assertion',text)
    def test_position_needs_predeclared_acceptance_rule(self):
        self.build();rows=self.rows();self.label(rows[0],position='correct')
        with self.assertRaisesRegex(ValueError,'threshold'):self.summarize(rows)
        self.assertFalse((self.root/'result/review-results.json').exists())
    def test_configured_position_labels_can_be_imported(self):
        self.policy.update(positionAcceptanceMeters=10,positionRule='synthetic fixture: all homologous points within 10m')
        self.write(self.pp,self.policy);self.build();rows=self.rows()
        self.label(rows[0],position='correct');self.label(rows[1],position='incorrect',name='unknown')
        summary=self.summarize(rows)
        self.assertEqual(summary['metrics']['position']['samplePassPercent'],50)
        self.assertEqual(summary['metrics']['name']['samplePassPercent'],100)
        self.assertEqual(summary['metrics']['name']['decidableSamplePercent'],50)
    def test_bundle_tamper_is_rejected(self):
        self.build();path=self.root/'bundle/bundle.json';path.write_text('{}',encoding='utf-8')
        self.save_rows(self.rows())
        with self.assertRaisesRegex(ValueError,'changed'):review.summarize(path,self.root/'decisions.csv',self.root/'result')
    def test_immutable_candidate_metadata_is_rejected(self):
        self.build();rows=self.rows();rows[0]['osm_id']='osm:999'
        with self.assertRaisesRegex(ValueError,'Immutable'):self.summarize(rows)
    def test_deleted_and_duplicate_samples_are_rejected(self):
        self.build();rows=self.rows();self.save_rows(rows[:1])
        with self.assertRaisesRegex(ValueError,'every'):review.summarize(self.root/'bundle/bundle.json',self.root/'decisions.csv',self.root/'result')
        (self.root/'decisions.csv').unlink();self.save_rows([rows[0],rows[0]])
        with self.assertRaisesRegex(ValueError,'duplicate'):review.summarize(self.root/'bundle/bundle.json',self.root/'decisions.csv',self.root/'result')
    def test_review_requires_evidence_and_known_reference_id(self):
        self.build();rows=self.rows();rows[0]['name_status']='correct'
        with self.assertRaisesRegex(ValueError,'reviewer'):self.summarize(rows)
    def test_correct_requires_reference_and_dates_are_checked(self):
        self.build();rows=self.rows();self.label(rows[0]);rows[0]['matched_reference_id']=''
        with self.assertRaisesRegex(ValueError,'identified'):self.summarize(rows)
    def test_invalid_calendar_date_is_rejected(self):
        self.build();rows=self.rows();self.label(rows[0]);rows[0]['evidence_date']='2026-02-30'
        with self.assertRaises(ValueError):self.summarize(rows)
    def test_csv_formula_prefix_is_escaped_and_html_is_safe(self):
        data=json.loads(self.osm.read_text(encoding='utf-8'));data['features'][0]['properties']['name']='=HYPERLINK("evil")';self.write(self.osm,data)
        self.build();rows=self.rows();self.assertTrue(any(r['osm_name'].startswith("'=") for r in rows))
        summary=self.summarize(rows);self.assertIsNone(summary['metrics']['name']['samplePassPercent'])
    def test_bad_geometries_scope_and_duplicate_ids_fail(self):
        data=json.loads(self.osm.read_text(encoding='utf-8'));data['features'][0]['geometry']['coordinates'][0][0]=115
        self.write(self.osm,data)
        with self.assertRaisesRegex(ValueError,'outside'):self.build()
        data['features'][0]=data['features'][1];self.write(self.osm,data)
        with self.assertRaisesRegex(ValueError,'Duplicate'):self.build()
    def test_existing_results_are_not_overwritten(self):
        self.build();before=(self.root/'bundle/review.csv').read_bytes()
        with self.assertRaises(FileExistsError):self.build()
        self.assertEqual((self.root/'bundle/review.csv').read_bytes(),before)
    def test_review_page_is_offline_and_untrusted_names_cannot_close_script(self):
        data=json.loads(self.osm.read_text(encoding='utf-8'))
        data['features'][0]['properties']['name']='</script><script>alert(1)</script>'
        self.write(self.osm,data);self.build()
        output=self.root/'review.html'
        result=review.review_page(self.root/'bundle/bundle.json',output)
        content=output.read_text(encoding='utf-8')
        self.assertEqual(result['samples'],2)
        self.assertNotIn('__ROAD_REVIEW_DATA__',content)
        self.assertNotIn('</script><script>alert(1)',content)
        self.assertIn('\\u003c/script>',content)
        self.assertNotIn('<script src=',content)
        payload=content.split('const DATA=',1)[1].split(';\nconst $=',1)[0]
        parsed=json.loads(payload)
        self.assertEqual(len(parsed['rows']),2)
        with self.assertRaises(FileExistsError):review.review_page(self.root/'bundle/bundle.json',output)
    def test_unknown_reference_id_is_rejected(self):
        self.build();rows=self.rows();self.label(rows[0]);rows[0]['matched_reference_id']='reference:missing'
        with self.assertRaisesRegex(ValueError,'outside'):self.summarize(rows)
    def test_unknown_is_not_a_failure_and_pending_is_preserved(self):
        self.build();rows=self.rows();self.label(rows[0],name='unknown')
        summary=self.summarize(rows)
        self.assertEqual(summary['metrics']['name']['counts']['unknown'],1)
        self.assertEqual(summary['metrics']['name']['counts']['pending'],1)
        self.assertEqual(summary['metrics']['name']['counts']['incorrect'],0)
        self.assertIsNone(summary['metrics']['name']['samplePassPercent'])
    def test_csv_from_another_acceptance_policy_is_not_replayed(self):
        first=self.build();rows=self.rows()
        self.policy.update(positionAcceptanceMeters=20,positionRule='different synthetic criterion')
        self.write(self.pp,self.policy);second=self.build('other-policy')
        self.assertNotEqual(first['batchId'],second['batchId'])
        self.save_rows(rows)
        with self.assertRaisesRegex(ValueError,'Immutable'):
            review.summarize(self.root/'other-policy/bundle.json',self.root/'decisions.csv',self.root/'result')


if __name__=='__main__':unittest.main()
