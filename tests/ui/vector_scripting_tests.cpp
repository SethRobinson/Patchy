#include "core/adjustment_layer.hpp"
#include "core/vector_live_shapes.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include <QApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include "ui/script_engine.hpp"
#include "ui/pattern_library.hpp"
#include "ui/gradient_library.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/layer_tree.hpp"
#include "core/layer_render_utils.hpp"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QDir>
#include <QFileInfo>
#include <cstdio>

namespace {
using namespace patchy::test::ui;
using patchy::ui::MainWindow;
using patchy::ui::ScriptEngineHost;

QJsonValue run(MainWindow& window, const QString& code) {
  auto& host = window.script_engine_host();
  ScriptEngineHost::RunOptions options;
  options.name = "vector-test"; options.unattended = true;
  const QString helpers = R"JS(
    function check(ok, message) { if (!ok) throw Error(message || 'check failed'); }
    function reject(fn) { var failed=false; try { fn(); } catch(e) { failed=true; } check(failed, 'expected refusal'); }
  )JS";
  const bool started = host.run_source(helpers + code, options);
  if (!started) {
    for (const auto& text : host.message_backlog()) { std::fprintf(stderr, "%s\n", text.toUtf8().constData()); }
  }
  CHECK(started);
  QElapsedTimer deadline; deadline.start();
  while (host.run_active() && deadline.elapsed() < 30000) { QApplication::processEvents(QEventLoop::AllEvents, 10); }
  QApplication::processEvents();
  CHECK(!host.run_active());
  if (host.last_run_had_error()) {
    for (const auto& text : host.message_backlog()) { std::fprintf(stderr, "%s\n", text.toUtf8().constData()); }
  }
  CHECK(!host.last_run_had_error());
  return host.last_result();
}
QString literal(const QString& text) {
  const auto json = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
  return QString::fromUtf8(json.mid(1, json.size() - 2));
}
// GitHub #798: the polygon geometry's cornerRadius rounds every outer corner (two knots a
// corner), as far as an edit may (every side keeps a straight part: a huge radius gives the
// limit's outline, not a circle); a negative radius is refused.
void ui_script_vector_polygon_corner_radius() {
  MainWindow window; show_window_empty(window);
  const auto result = run(window, R"JS(
    var d=app.newDocument(200,200);
    var p=d.addShape('Rounded',{type:'polygon',cx:100,cy:100,radius:60,sides:6,cornerRadius:9});
    var big=d.addShape('Big',{type:'polygon',cx:100,cy:100,radius:40,sides:5,starInset:40,cornerRadius:5000});
    check(p.getShape().path.subpaths[0].anchors.length===12);
    check(big.getShape().path.subpaths[0].anchors.length===15);
    reject(function(){ d.addShape('Bad',{type:'polygon',cx:10,cy:10,radius:5,cornerRadius:-1}); });
    var round=d.addShape('Round',{type:'polygon',cx:100,cy:100,radius:80,sides:5,cornerRadius:5000});
    patchy.setResult({rounded:p.id, round:round.id});
  )JS").toObject();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto* rounded = doc.find_layer(result["rounded"].toString().toULongLong());
  CHECK(rounded != nullptr && rounded->vector_shape() != nullptr);
  if (rounded == nullptr || rounded->vector_shape() == nullptr) return;
  const auto expected = patchy::generate_polygon_subpath(100.0, 100.0, 60.0, -std::numbers::pi / 2.0, 6, 0, 9.0);
  const auto& actual = rounded->vector_shape()->path.subpaths.front().anchors;
  CHECK(actual.size() == expected.anchors.size());
  for (std::size_t i = 0; i < std::min(actual.size(), expected.anchors.size()); ++i) {
    CHECK(std::abs(actual[i].anchor_x - expected.anchors[i].anchor_x) < 1e-6 &&
          std::abs(actual[i].out_y - expected.anchors[i].out_y) < 1e-6);
  }
  // The huge radius: three quarters of the pentagon's inscribed circle, so a quarter of each
  // side stays straight.
  const auto* round = doc.find_layer(result["round"].toString().toULongLong());
  CHECK(round != nullptr && round->vector_shape() != nullptr);
  if (round == nullptr || round->vector_shape() == nullptr) return;
  const double limit = 0.75 * 80.0 * std::cos(std::numbers::pi / 5.0);
  const auto limited = patchy::generate_polygon_subpath(100.0, 100.0, 80.0, -std::numbers::pi / 2.0, 5, 0, limit);
  const auto& capped = round->vector_shape()->path.subpaths.front().anchors;
  CHECK(capped.size() == 10 && limited.anchors.size() == 10);
  for (std::size_t i = 0; i < std::min(capped.size(), limited.anchors.size()); ++i) {
    CHECK(std::abs(capped[i].anchor_x - limited.anchors[i].anchor_x) < 1e-6 &&
          std::abs(capped[i].anchor_y - limited.anchors[i].anchor_y) < 1e-6);
  }
  const double side = 2.0 * 80.0 * std::sin(std::numbers::pi / 5.0);
  CHECK(std::abs(std::hypot(capped[2].anchor_x - capped[1].anchor_x, capped[2].anchor_y - capped[1].anchor_y) -
                 (0.25 * side)) < 1e-6);
}
// GitHub #820: the polygon geometry's innerRadius, leftCurve and rightCurve shape a star for
// every point alike. At 0 the path is the plain star's and the layer stays a plain path; a
// star that uses them keeps its live parameters (Properties edits it, a PSD carries them).
// A plain polygon ignores them, values out of range are refused, and a huge innerRadius
// stops at what an edit may store.
void ui_script_vector_star_inner_radius_and_curves() {
  MainWindow window; show_window_empty(window);
  const auto result = run(window, R"JS(
    var d=app.newDocument(300,300);
    var base={type:'polygon',cx:150,cy:150,radius:100,sides:5,starInset:50};
    function star(name, extra) { var g={}; for (var k in base) g[k]=base[k]; for (var e in extra) g[e]=extra[e]; return d.addShape(name,g); }
    function knots(layer) { return layer.getShape().path.subpaths[0].anchors; }
    var plain=star('Plain',{});
    var zero=star('Zero',{innerRadius:0,leftCurve:0,rightCurve:0});
    check(JSON.stringify(zero.getShape().path)===JSON.stringify(plain.getShape().path),'zero values keep the path');
    var inner=star('Inner',{innerRadius:8});
    check(knots(inner).length===15);
    var petals=star('Petals',{leftCurve:60,rightCurve:60});
    var tip=knots(petals)[0];
    check(knots(petals).length===10 && tip.outX!==tip.x && tip.inX!==tip.x,'both sides bow');
    var wheel=star('Wheel',{rightCurve:60});
    tip=knots(wheel)[0];
    check(tip.outX!==tip.x && tip.inX===tip.x && tip.inY===tip.y,'only the right side bows');
    var both=star('Both',{cornerRadius:4,innerRadius:4,leftCurve:-40,rightCurve:-40});
    check(knots(both).length===20);
    var huge=star('Huge',{innerRadius:5000});
    check(knots(huge).length===15);
    var pentagon=d.addShape('Pentagon',{type:'polygon',cx:150,cy:150,radius:100,sides:5,innerRadius:8,leftCurve:50,rightCurve:50});
    check(knots(pentagon).length===5 && knots(pentagon)[0].outX===knots(pentagon)[0].x);
    var far=star('Far',{leftCurve:200,rightCurve:-200});
    check(knots(far).length===10,'the curves run to 200');
    reject(function(){ star('Bad',{innerRadius:-1}); });
    reject(function(){ star('Bad',{leftCurve:201}); });
    reject(function(){ star('Bad',{rightCurve:-201}); });
    check(petals.getShape().liveShapes.length===0,'polygons stay out of liveShapes');
    patchy.setResult({plain:plain.id, petals:petals.id, huge:huge.id, pentagon:pentagon.id});
  )JS").toObject();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto content = [&](const char* key) -> const patchy::VectorShapeContent* {
    const auto* layer = doc.find_layer(result[QLatin1String(key)].toString().toULongLong());
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer != nullptr ? layer->vector_shape() : nullptr;
  };
  const auto* plain = content("plain");
  const auto* petals = content("petals");
  const auto* huge = content("huge");
  const auto* pentagon = content("pentagon");
  if (plain == nullptr || petals == nullptr || huge == nullptr || pentagon == nullptr) return;
  CHECK(plain->origination.empty() && pentagon->origination.empty());
  CHECK(petals->origination.size() == 1 && huge->origination.size() == 1);
  if (petals->origination.size() != 1 || huge->origination.size() != 1) return;
  const auto& live = petals->origination.front();
  CHECK(live.kind == patchy::LiveShapeKind::Polygon && live.polygon_sides == 5 && live.polygon_star_inset == 50);
  CHECK(live.polygon_left_curve == 60 && live.polygon_right_curve == 60 && live.polygon_inner_radius == 0.0);
  CHECK(live.left == 50.0 && live.top == 50.0 && live.right == 250.0 && live.bottom == 250.0);
  CHECK(patchy::resolve_live_shape_group(petals->path, petals->origination, live.index).has_value());
  const auto& capped = huge->origination.front();
  CHECK(std::abs(capped.polygon_inner_radius - patchy::live_polygon_edit_inner_radius_limit(capped)) < 1e-9);
  CHECK(capped.polygon_inner_radius > 1.0 && capped.polygon_inner_radius < 100.0);
}
void ui_script_vector_native_shapes_and_point_edits() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(128,128);
    var e=d.addShape('Eye',{type:'ellipse',x:10,y:20,width:60,height:40},{fill:'#e0a060',stroke:{width:3,paint:'#543322'}});
    d.addShape('Box',{type:'roundedRectangle',x:80,y:20,width:30,height:50,radii:[2,4,6,8]});
    d.addShape('Arrow',{type:'line',x1:10,y1:90,x2:90,y2:100,weight:3,arrowEnd:true});
    d.addShape('Star',{type:'polygon',cx:90,cy:80,radius:15,sides:5,starInset:45});
    var s=e.getShape(); check(s.liveShapes[0].geometry.type==='ellipse');
    check(Array.isArray(s.path.subpaths) && Array.isArray(s.path.subpaths[0].anchors),'plain detached arrays');
    check(s.stroke.alignment==='inside' && s.stroke.enabled);
    s.path.subpaths[0].anchors[0].x=999;
    check(e.getShape().path.subpaths[0].anchors[0].x!==999,'snapshot must be detached');
    patchy.setResult({eye:e.id, box:d.findLayer('Box').id});
  )JS");
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto result = window.script_engine_host().last_result().toObject();
  const auto* eye = doc.find_layer(result["eye"].toString().toULongLong());
  CHECK(eye && eye->vector_shape());
  patchy::LiveShapeParams expected;
  expected.kind = patchy::LiveShapeKind::Ellipse; expected.left = 10; expected.top = 20; expected.right = 70; expected.bottom = 60;
  CHECK(eye->vector_shape()->path.subpaths == patchy::generate_live_shape_subpaths(expected));
  const auto before = eye->vector_shape()->path;
  run(window, R"JS(
    var d=app.activeDocument, e=d.findLayer('Eye');
    e.updateShape({fill:'#ffcc88',stroke:{width:5}});
    check(e.getShape().liveShapes.length===1);
    var p=e.getShape().path;
    p.subpaths[0].anchors[0].x+=4; p.subpaths[0].anchors[0].outY-=6;
    e.updateShape({path:p});
    check(e.getShape().liveShapes.length===0);
    d.findLayer('Box').updateShape({geometry:{type:'roundedRectangle',x:78,y:22,width:32,height:48,radius:7},group:0});
  )JS");
  run(window, "check(app.activeDocument.undo());");
  CHECK(doc.find_layer(result["eye"].toString().toULongLong())->vector_shape()->path == before);
  run(window, "check(app.activeDocument.redo());");
  CHECK(doc.find_layer(result["eye"].toString().toULongLong())->vector_shape()->origination.empty());
  // Preserve imported bookkeeping when the requested edit only changes appearance.
  auto* imported = patchy::ui::MainWindowTestAccess::document(window).find_layer(result["eye"].toString().toULongLong());
  auto content = *std::as_const(*imported).vector_shape();
  content.path.fill_rule_value = 7; content.path.initial_fill_value = 9;
  content.fill.gradient_noise_pre_seed = 123;
  imported->set_vector_shape(content);
  imported->unknown_psd_blocks().push_back({"test", {1,2,3,4}});
  run(window, "app.activeDocument.findLayer('Eye').updateShape({stroke:{width:2}});");
  const auto* preserved = doc.find_layer(result["eye"].toString().toULongLong());
  CHECK(preserved->vector_shape()->path.fill_rule_value == 7);
  CHECK(preserved->vector_shape()->path.initial_fill_value == 9);
  CHECK(preserved->vector_shape()->fill.gradient_noise_pre_seed == 123);
  CHECK(std::any_of(preserved->unknown_psd_blocks().begin(), preserved->unknown_psd_blocks().end(),
      [](const auto& block) { return block.key == "test" && block.payload == std::vector<std::uint8_t>{1,2,3,4}; }));
}
void ui_script_vector_refusals_and_reads_preserve_state() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(64,64);
    d.addShape('Shape',{type:'rectangle',x:4,y:4,width:30,height:30});
    d.addPath('Saved',d.findLayer('Shape').getShape().path);
  )JS");
  auto& host = window.script_engine_host(); const auto before = host.automation_fingerprint();
  run(window, R"JS(
    var d=app.activeDocument,s=d.findLayer('Shape');
    d.listVectorResources(); s.getShape(); s.getVectorMask(); d.paths[0].getPath();
    reject(function(){d.addShape('Bad',{type:'ellipse',x:NaN,y:1,width:4,height:4});});
    reject(function(){d.addShape('Bad',{type:'ellipse',x:1,y:1,width:-4,height:4});});
    reject(function(){s.updateShape({fill:'#ff0000',stroke:{width:Infinity}});});
    reject(function(){s.updateShape({fill:{type:'pattern',source:'library',resourceId:'missing'}});});
    reject(function(){s.updateShape({unknown:1});});
    reject(function(){s.updateShape({path:{subpaths:[]}});});
    reject(function(){s.setVectorMask({path:s.getShape().path});});
    reject(function(){s.updateShape({geometry:{type:'ellipse',x:1,y:1,width:2,height:2},path:s.getShape().path});});
    reject(function(){s.transformShape([0,0,0,0,0,0]);});
    reject(function(){d.moveLayers([s],{parentId:s.id});});
    reject(function(){d.paths[0].moveTo(999);});
    reject(function(){d.paths[0].moveTo(NaN);});
    reject(function(){d.paths[0].moveTo(0.5);});
    reject(function(){d.getPath('999999');});
    s.updateShape({fill:s.getShape().fill});
  )JS");
  CHECK(host.automation_fingerprint() == before);
  run(window, "app.activeDocument.findLayer('Shape').locked=true;");
  const auto locked = host.automation_fingerprint();
  run(window, "var s=app.activeDocument.findLayer('Shape'); check(!s.getShape().editable); reject(function(){s.updateShape({fill:'#ff0000'});});");
  CHECK(host.automation_fingerprint() == locked);
  run(window, "app.activeDocument.findLayer('Shape').locked=false;");
  auto& imported = *patchy::ui::MainWindowTestAccess::document(window).find_layer(
      std::as_const(patchy::ui::MainWindowTestAccess::document(window)).layers().back().id());
  imported.metadata()[patchy::kLayerMetadataVectorLock] = "preserved-import";
  const auto unsupported = host.automation_fingerprint();
  run(window, "var s=app.activeDocument.findLayer('Shape'); check(!s.getShape().editable); reject(function(){s.updateShape({fill:'#ff0000'});});");
  CHECK(host.automation_fingerprint() == unsupported);
}
void ui_script_vector_boolean_groups_and_transforms() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(128,128);
    var a=d.addShape('Outer',{type:'rectangle',x:10,y:10,width:60,height:60});
    var b=d.addShape('Hole',{type:'ellipse',x:25,y:25,width:30,height:30});
    var cut=d.combineShapes([a,b],'subtract');
    check(cut.getShape().path.subpaths.length===2);
    var p=cut.getShape().path; p.subpaths[1].anchors[0].x+=2;
    cut.updateShape({path:p});
    check(cut.getShape().liveShapes.length===1,'untouched live group retained');
    var eye=d.addShape('Eye',{type:'ellipse',x:80,y:20,width:10,height:10});
    var group=d.groupLayers([eye,cut],'Cat');
    check(group.children[0].id===cut.id && group.children[1].id===eye.id);
    group.transformShape([1,0,0,1,5,7]);
    check(eye.getShape().liveShapes[0].geometry.x===85);
    eye.transformShape([0,1,-1,0,128,0]);
    check(eye.getShape().liveShapes.length===0);
    var folder=d.addGroup('Other');
    d.moveLayers([eye],{parentId:folder.id,index:0});
    check(folder.children[0].id===eye.id && group.children.length===1);
    reject(function(){d.moveLayers([folder],{parentId:eye.id});});
    var pixel=d.addLayer('Raster'); d.moveLayers([pixel],{parentId:folder.id});
    var prior=JSON.stringify(eye.getShape());
    reject(function(){folder.transformShape([2,0,0,2,0,0]);});
    check(prior===JSON.stringify(eye.getShape()),'mixed group prevalidation');
  )JS");
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto& root = std::as_const(doc).layers();
  CHECK(patchy::layer_tree_count(root) >= 5);
}
void ui_script_vector_masks_paths_selection_and_history() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(64,64);
    var face=d.addShape('Artwork',{type:'ellipse',x:8,y:8,width:48,height:48},{fill:'#ffaa66'});
    var p=face.getShape().path, s=d.groupLayers([face],'Face');
    var work=d.setWorkPath(p), id=work.id;
    work.save('Outline'); check(work.kind==='saved' && work.id===id && d.workPath===null);
    var copy=work.duplicate('Copy'); copy.moveTo(0); check(d.paths[0].id===copy.id);
    d.clippingPath=work; check(d.clippingPath.id===work.id);
    copy.transform([1,0,0,1,2,0]); copy.activate();
    s.setVectorMask({path:copy.getPath(),density:70,feather:1});
    check(s.getVectorMask().linked && s.getVectorMask().enabled);
    s.transformVectorMask([1,0,0,1,-2,0]);
    d.selection.fromPath(p,{feather:1}); check(d.selection.exists);
    var traced=d.selection.toPath({tolerance:1}); check(traced.subpaths.length>0);
    d.setWorkPath(traced);
    patchy.setResult({shape:s.id, saved:work.id, copy:copy.id});
  )JS");
  const auto state = window.script_engine_host().last_result().toObject();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(doc.paths().size() == 3);
  const auto shape_id = state["shape"].toString().toULongLong();
  CHECK(doc.find_layer(shape_id)->vector_mask());
  run(window, "var s=app.activeDocument.findLayer('Face'); s.rasterizeVectorMask(); check(s.getVectorMask()===null);");
  CHECK(doc.find_layer(shape_id)->mask().has_value());
  run(window, "check(app.activeDocument.undo());");
  CHECK(doc.find_layer(shape_id)->vector_mask());
  CHECK(!doc.find_layer(shape_id)->mask());
  run(window, R"JS(
    var d=app.activeDocument, p=d.paths[0]; p.remove(); reject(function(){p.getPath();});
    var s=d.findLayer('Face'); s.removeVectorMask();
    s.setVectorMask({path:{subpaths:[]},inverted:true}); check(s.getVectorMask().inverted);
    s.setVectorMask({enabled:false}); check(!s.getVectorMask().enabled);
  )JS");
  CHECK(patchy::vector_mask_alpha_at(*doc.find_layer(shape_id), 30, 30) == 1.0F);
  run(window, "app.activeDocument.findLayer('Face').rasterizeVectorMask();");
  CHECK(!doc.find_layer(shape_id)->vector_mask() && !doc.find_layer(shape_id)->mask());
}
void ui_script_vector_all_paints_and_pattern_collision() {
  MainWindow window; show_window_empty(window);
  run(window, "app.newDocument(96,96);");
  auto& host = window.script_engine_host();
  host.vector_pattern_library().restore_default_patterns();
  host.vector_gradient_library().restore_default_gradients();
  CHECK(!host.vector_pattern_library().entries().empty());
  const auto entry = host.vector_pattern_library().entries().front();
  const auto resource = host.vector_pattern_library().resource_for_entry(entry.storage_id);
  CHECK(resource.has_value());
  auto collision = *resource;
  collision.tile = patchy::PixelBuffer(1, 1, patchy::PixelFormat::rgba8());
  collision.tile.pixel(0, 0)[0] = 255; collision.tile.pixel(0, 0)[3] = 255;
  patchy::ui::MainWindowTestAccess::document(window).metadata().patterns.adopt(collision);
  run(window, QString(R"JS(
    var d=app.activeDocument;
    var p=d.addShape('Pattern',{type:'rectangle',x:5,y:5,width:30,height:30},
      {fill:{type:'pattern',source:'library',resourceId:%1,scale:0.5},
       stroke:{width:4,paint:{type:'pattern',source:'library',resourceId:%1}}});
    check(p.getShape().fill.resourceId!==%2,'collision must adopt different id');
    check(p.getShape().fill.resourceId===p.getShape().stroke.paint.resourceId);
    var types=['linear','radial','angle','reflected','diamond'];
    types.forEach(function(type,i){d.addShape(type,{type:'ellipse',x:8+i*14,y:44,width:18,height:18},
      {fill:{type:'gradient',gradient:{type:type,colorStops:[{position:0,color:'#ff0000'},{position:1,color:'#0000ff'}],
      alphaStops:[{position:0,opacity:1},{position:1,opacity:0.5}],smoothness:0}}});});
    d.addFillLayer('Noise',{type:'gradient',gradient:{form:'noise',noise:{seed:42,roughness:2200}}});
    var resources=d.listVectorResources(); check(resources.gradients.length>0 && resources.customShapes.length>0);
    p.updateShape({stroke:{paint:{type:'gradient',gradient:{presetId:resources.gradients[0].presetId}},cap:'round',join:'round',dashes:[2,1]}});
    d.addShape('Custom',{type:'custom',resourceId:resources.customShapes[0].resourceId,x:30,y:30,width:20,height:20});
    patchy.setResult(p.getShape().fill.resourceId);
  )JS").arg(literal(entry.storage_id), literal(QString::fromStdString(entry.id.toStdString()))));
  const auto id = host.last_result().toString().toStdString();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(doc.metadata().patterns.find(id));
  CHECK(patchy::ui::presets::pattern_tiles_equal(doc.metadata().patterns.find(id)->tile, resource->tile));
  CHECK(doc.metadata().patterns.find(collision.id)->tile.width() == 1);
}
// GitHub #548 follow-up: a 0 dash is a dot, so a Dotted stroke read back from
// getShape() writes again; a pattern with no length is still refused.
void ui_script_vector_stroke_accepts_zero_length_dots() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(64,64);
    var s=d.addShape('Dots',{type:'rectangle',x:8,y:8,width:40,height:40},
      {fill:'none',stroke:{width:4,paint:'#000000',cap:'round',dashes:[0,2]}});
    var stroke=s.getShape().stroke;
    check(stroke.dashes.length===2 && stroke.dashes[0]===0 && stroke.dashes[1]===2,'dots kept');
    s.updateShape({stroke:{dashes:stroke.dashes}});
    s.updateShape({stroke:{dashes:[6,2,1,2]}});
    check(s.getShape().stroke.dashes.join(',')==='6,2,1,2','custom pattern');
    reject(function(){ s.updateShape({stroke:{dashes:[0,0]}}); });
    reject(function(){ s.updateShape({stroke:{dashes:[2,-1]}}); });
    patchy.setResult(s.getShape().stroke.dashes.join(','));
  )JS");
  CHECK(window.script_engine_host().last_result().toString() == QStringLiteral("6,2,1,2"));
}

void ui_script_vector_path_raster_painting() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(64,64), paint=d.addLayer('Paint');
    var p={subpaths:[{closed:false,anchors:[{x:8,y:8},{x:40,y:8},{x:40,y:40}]}]};
    paint.strokePath(p,{color:'#ff0000',size:3,seed:1});
    var data=paint.getPixels(), a=new Uint8Array(data.data);
    function alpha(x,y){return a[((y-data.y)*data.width+x-data.x)*4+3]||0;}
    check(alpha(25,8)>0); check(alpha(20,20)===0,'no implied closing stroke');
    d.selection.selectRect(20,10,15,15);
    paint.fillPath(p,{paint:'#00ff00'});
    patchy.setResult(paint.id);
  )JS");
  const auto id = window.script_engine_host().last_result().toString().toULongLong();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto* layer = doc.find_layer(id); CHECK(layer);
  const auto& pixels = layer->pixels(); const auto bounds = layer->bounds();
  CHECK(pixels.pixel(30 - bounds.x, 15 - bounds.y)[1] == 255);
  CHECK(pixels.pixel(38 - bounds.x, 20 - bounds.y)[3] == 0);
}
void ui_script_vector_psd_svg_unicode_round_trip() {
  MainWindow window; show_window_empty(window); window.set_cli_automation_mode(true);
  auto& patterns = window.script_engine_host().vector_pattern_library();
  patchy::PixelBuffer tile(2, 2, patchy::PixelFormat::rgba8()); tile.clear(255);
  tile.pixel(0, 0)[0] = 0; tile.pixel(1, 1)[1] = 0;
  const auto pattern_id = patterns.add_pattern("Vector round trip", tile);
  CHECK(!pattern_id.isEmpty());
  ensure_artifact_dir();
  const auto folder = QFileInfo("test-artifacts/vector-scripting").absoluteFilePath(); CHECK(QDir().mkpath(folder));
  const auto name = QString::fromUtf8(patchy::test::utf8_string(patchy::test::kUnicodePathStems[0]).c_str());
  run(window, QString(R"JS(
    var d=app.newDocument(80,80);
    var s=d.addShape('Cat face',{type:'ellipse',x:10,y:10,width:60,height:55},{fill:'#ffaa77'});
    var p=s.getShape().path; d.clippingPath=d.addPath('Silhouette',p); d.setWorkPath(p);
    var masked=d.groupLayers([s],'Masked face'); masked.setVectorMask({path:p,density:90,feather:1.5,linked:false});
    d.addShape('Gradient',{type:'rectangle',x:5,y:60,width:20,height:12},
      {fill:{type:'gradient',gradient:{type:'linear',angle:30,colorStops:[{position:0,color:'#ffcc66'},{position:1,color:'#994433'}]}}});
    d.addShape('Pattern',{type:'rectangle',x:45,y:60,width:20,height:12},
      {fill:{type:'pattern',source:'library',resourceId:%2,scale:1}});
    d.addShape('Unfilled smile',{type:'path',path:{subpaths:[{closed:false,anchors:[
      {x:30,y:35,outX:30,outY:50},{x:50,y:35,inX:50,inY:50}]}]}},
      {fill:'none',stroke:{paint:'#774422',width:3}});
    d.addShape('No outline',{type:'ellipse',x:25,y:20,width:5,height:5},
      {fill:'#ffffff',stroke:{paint:'none',width:10}});
    var stem=%1;
    check(d.saveAs(stem+'.psd'),'PSD save'); d.close();
    var re=app.open(stem+'.psd'), rs=re.findLayer('Cat face');
    check(rs.isShape && rs.getShape().liveShapes.length===1,'PSD editable shape');
    var rm=re.findLayer('Masked face').getVectorMask();
    check(rm!==null && Math.abs(rm.density-90)<0.3 && rm.feather===1.5 && !rm.linked,'PSD editable group mask');
    check(re.paths.length===2 && re.clippingPath.name==='Silhouette','PSD saved/work/clipping paths');
    check(re.findLayer('Gradient').getShape().fill.gradient.colorStops.length===2,'PSD gradient');
    check(re.findLayer('Pattern').getShape().fill.source==='document','PSD pattern');
    check(!re.findLayer('Unfilled smile').getShape().stroke.fillEnabled,'PSD None fill');
    check(!re.findLayer('No outline').getShape().stroke.enabled,'PSD None stroke');
    check(re.listVectorResources().patterns.some(function(p){return p.source==='document';}),'PSD adopted resource');
    re.findLayer('Masked face').removeVectorMask(); check(re.saveAs(stem+'.svg'),'SVG save'); re.close();
    var svg=app.open(stem+'.svg');
    function hasShape(layers){return layers.some(function(l){return l.isShape || (l.isGroup && hasShape(l.children));});}
    check(hasShape(svg.layers),'SVG native shape');
    check(svg.renderPreview(stem+'.png',{maxWidth:80,maxHeight:80}).width===80,'SVG preview size');
  )JS").arg(literal(folder + '/' + name), literal(pattern_id)));
  CHECK(QFileInfo::exists(folder + '/' + name + ".psd"));
  CHECK(QFileInfo::exists(folder + '/' + name + ".svg"));
  CHECK(patterns.remove_pattern(pattern_id));
}
// GitHub #622 follow-up: lines take arrowConcavity, and updateShape keeps a line's head
// proportions and concavity when the new geometry leaves them out.
void ui_script_vector_line_arrowheads_keep_proportions() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(200,120);
    var l=d.addShape('Arrow',{type:'line',x1:20,y1:60,x2:180,y2:60,weight:4,arrowEnd:true,arrowWidth:12,arrowLength:32,arrowConcavity:20});
    var g=l.getShape().liveShapes[0].geometry;
    check(g.arrowConcavity===20 && g.arrowWidth===12 && g.arrowLength===32, 'created '+JSON.stringify(g));
    l.updateShape({geometry:{type:'line',x1:20,y1:60,x2:180,y2:60,weight:8,arrowEnd:true}});
    g=l.getShape().liveShapes[0].geometry;
    check(g.weight===8 && g.arrowWidth===24 && g.arrowLength===64 && g.arrowConcavity===20, 'kept '+JSON.stringify(g));
    l.updateShape({geometry:{type:'line',x1:20,y1:60,x2:180,y2:60,weight:8,arrowEnd:true,arrowWidth:40,arrowConcavity:-10}});
    g=l.getShape().liveShapes[0].geometry;
    check(g.arrowWidth===40 && g.arrowLength===64 && g.arrowConcavity===-10, 'named values win '+JSON.stringify(g));
    reject(function(){l.updateShape({geometry:{type:'line',x1:0,y1:0,x2:10,y2:0,arrowConcavity:51}});});
    reject(function(){l.updateShape({geometry:{type:'line',x1:0,y1:0,x2:10,y2:0,arrowConcavity:2.5}});});
    var n=d.addShape('Plain',{type:'line',x1:20,y1:20,x2:180,y2:20,weight:2,arrowStart:true});
    g=n.getShape().liveShapes[0].geometry;
    check(g.arrowWidth===8 && g.arrowLength===10 && g.arrowConcavity===0, 'defaults '+JSON.stringify(g));
  )JS");
}
// local-051: a scripted line's stroke is centered unless the style names an alignment (an
// Inside stroke never shows past the line's weight), the other shapes keep Inside, and a
// head may be up to 30000 px on any weight.
void ui_script_vector_line_stroke_centers_and_heads_grow() {
  MainWindow window; show_window_empty(window);
  run(window, R"JS(
    var d=app.newDocument(400,300);
    var l=d.addShape('Line',{type:'line',x1:20,y1:60,x2:380,y2:60,weight:4},{stroke:{width:20,paint:'#ff0000'}});
    check(l.getShape().stroke.alignment==='center', 'line '+l.getShape().stroke.alignment);
    check(l.bounds.height>=23 && l.bounds.height<=25, 'thick '+JSON.stringify(l.bounds));
    var i=d.addShape('Inside',{type:'line',x1:20,y1:120,x2:380,y2:120,weight:4},{stroke:{width:20,alignment:'inside'}});
    check(i.getShape().stroke.alignment==='inside', 'named alignment wins');
    var r=d.addShape('Box',{type:'rectangle',x:20,y:160,width:80,height:60},{stroke:{width:6}});
    check(r.getShape().stroke.alignment==='inside', 'rectangle '+r.getShape().stroke.alignment);
    var p=d.addShape('Star',{type:'polygon',cx:200,cy:200,radius:30},{stroke:{width:6}});
    check(p.getShape().stroke.alignment==='inside', 'polygon '+p.getShape().stroke.alignment);
    var a=d.addShape('Arrow',{type:'line',x1:20,y1:250,x2:380,y2:250,weight:2,arrowEnd:true,arrowWidth:3000,arrowLength:30000});
    var g=a.getShape().liveShapes[0].geometry;
    check(g.arrowWidth===3000 && g.arrowLength===30000, 'large '+JSON.stringify(g));
    reject(function(){d.addShape('Bad',{type:'line',x1:0,y1:0,x2:10,y2:0,arrowEnd:true,arrowLength:30001});});
    a.updateShape({geometry:{type:'line',x1:20,y1:250,x2:380,y2:250,weight:200,arrowEnd:true}});
    g=a.getShape().liveShapes[0].geometry;
    check(g.weight===200 && g.arrowWidth===30000 && g.arrowLength===30000, 'scaled heads stop at 30000 '+JSON.stringify(g));
  )JS");
}
}  // namespace
std::vector<patchy::test::TestCase> vector_scripting_tests() {
  return {{"ui_script_vector_native_shapes_and_point_edits", ui_script_vector_native_shapes_and_point_edits},
          {"ui_script_vector_polygon_corner_radius", ui_script_vector_polygon_corner_radius},
          {"ui_script_vector_star_inner_radius_and_curves", ui_script_vector_star_inner_radius_and_curves},
    {"ui_script_vector_refusals_and_reads_preserve_state", ui_script_vector_refusals_and_reads_preserve_state},
    {"ui_script_vector_boolean_groups_and_transforms", ui_script_vector_boolean_groups_and_transforms},
    {"ui_script_vector_masks_paths_selection_and_history", ui_script_vector_masks_paths_selection_and_history},
    {"ui_script_vector_all_paints_and_pattern_collision", ui_script_vector_all_paints_and_pattern_collision},
    {"ui_script_vector_path_raster_painting", ui_script_vector_path_raster_painting},
    {"ui_script_vector_stroke_accepts_zero_length_dots", ui_script_vector_stroke_accepts_zero_length_dots},
    {"ui_script_vector_psd_svg_unicode_round_trip", ui_script_vector_psd_svg_unicode_round_trip},
    {"ui_script_vector_line_arrowheads_keep_proportions", ui_script_vector_line_arrowheads_keep_proportions},
    {"ui_script_vector_line_stroke_centers_and_heads_grow", ui_script_vector_line_stroke_centers_and_heads_grow}};
}
