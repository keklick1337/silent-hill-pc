# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Vladislav Tislenko (keklick1337)
"""What tools/scripts/check_editor.py tries on the running map editor: groups of checks, each with an editor and a mod
of its own. A place is in metres of the map or a name of a panel, a tool or a key, never a pixel."""
import json

from editor_driver import CheckError, check

PANELS = ('main', 'scene', 'inspector', 'workspace', 'models', 'layers', 'mesh', 'collision', 'textures', 'help',
          'rooms', 'cameras', 'camview')
TOOLS = ('select', 'move', 'rotate', 'scale', 'extrude', 'draw_polygon', 'cut', 'paint', 'eyedropper', 'add_quad',
         'add_box', 'add_plane', 'add_stairs', 'add_wall_strip', 'collision_floor', 'collision_wall', 'measure', 'uv',
         'floor_ramp', 'meet', 'walk_here', 'weld')
BOX = [2, 2, 2]


def difference(got, wanted, path=''):
    """Where the two differ first, or nothing. The answers round to 0.0001, a source file to 0.00001."""
    number = (int, float)
    if float in (type(got), type(wanted)) and isinstance(got, number) and isinstance(wanted, number):
        return None if abs(got - wanted) < 0.00021 else '%s is %s instead of %s' % (path, got, wanted)
    if type(got) is not type(wanted):
        return '%s is %s instead of %s' % (path, json.dumps(got)[:80], json.dumps(wanted)[:80])
    if isinstance(got, dict):
        if list(got) != list(wanted):
            return '%s holds %s instead of %s' % (path or 'it', sorted(got), sorted(wanted))
        pairs = [(k, got[k], wanted[k]) for k in got]
    elif isinstance(got, list):
        if len(got) != len(wanted):
            return '%s holds %d instead of %d' % (path or 'it', len(got), len(wanted))
        pairs = list(zip(range(len(got)), got, wanted))
    else:
        return None if got == wanted else '%s is %s instead of %s' % (path, got, wanted)
    return next((d for k, x, y in pairs if (d := difference(x, y, '%s/%s' % (path, k)))), None)


def same(got, wanted, what):
    if wrong := difference(got, wanted):
        raise CheckError('%s: %s' % (what, wrong))


def shape(e, key=None):
    """The points, faces and pictures of a mesh, by its key or the open one."""
    mesh = e.mesh(**({'key': key} if key else {}))
    return {part: mesh[part] for part in ('points', 'faces', 'materials')}


def new_mesh(e, name, position, size=BOX):
    key = e.tool('mesh_new', position=position, name=name)['key']
    e.op('add_box', at=[0, 0, 0], size=size)
    return key


def leave(e):
    e.tool('mesh_edit', part='none')


def sound(e, key=None):
    """Every face has three points or more, each once and there, and a direction; every coordinate is a number."""
    mesh = shape(e, key)
    for i, face in enumerate(mesh['faces']):
        v = face['v']
        check(len(v) >= 3 and len(set(v)) == len(v), 'face %d holds the points %s' % (i, v))
        check(all(0 <= p < len(mesh['points']) for p in v), 'face %d names points that are not there' % i)
        check(len(face['uv']) == len(v), 'face %d has %d texture coordinates' % (i, len(face['uv'])))
        check(sum(n * n for n in face['normal']) > 0.9, 'face %d has no direction' % i)


def undo_all(e):
    count = 0
    while e.ask('undo')[1] is None:
        count += 1
        check(count < 500, 'the undo list has no end')
    return count


# --- groups ---

def build(e):
    """A room of primitives: every mesh operation one step, undone and done again; pictures; save, reload, restart."""
    first = e.scene()
    check(not first['items'] and not first['unsaved'] and first['editor_open'], 'the mod starts empty')
    key = e.tool('mesh_new', position=[40, 0, 40], name='room')['key']
    picture = next(v for v in e.tool('list_textures', limit=1).values() if isinstance(v, list))[0]
    texture = {'texture': picture['texture'], 'palette': picture.get('palette', -1)}
    e.tool('set_brush', texture=texture['texture'], palette=texture['palette'], texels_per_metre=64)
    states = [shape(e)]

    def step(op, left=None, /, **arguments):
        answer = e.op(op, **arguments)
        states.append(shape(e))
        check(states[-1] != states[-2], '%s changed nothing' % op)
        sound(e)
        if left is not None:
            check(len(states[-1]['faces']) == left, '%s left %d faces instead of %d'
                  % (op, len(states[-1]['faces']), left))
        return answer

    step('add_box', 6, at=[0, 0, 0], size=BOX)
    step('add_quad', 7, at=[6, 0, 0], size=[2, 0, 2])
    step('add_plane', 8, corners=[[4, 0, 4], [6, 0, 4]], height=2.5)
    step('add_wall_strip', 10, corners=[[8, 0, 0], [8, 0, 4], [12, 0, 4]], height=3)
    step('add_stairs', at=[0, 0, 8], size=[2, 1, 2], steps=4)
    faces = len(states[-1]['faces'])
    # An L: a floor that turns inward.
    step('add_polygon', faces + 1, corners=[[0, 0, 14], [4, 0, 14], [4, 0, 18], [3, 0, 18], [3, 0, 15], [0, 0, 15]])
    step('translate', faces=[6], by=[0, -0.5, 0])
    step('rotate', faces=[6], axis=1, degrees=30)
    step('scale', faces=[6], factors=[2, 1, 1.5])
    step('extrude', faces=[6], by=[0, -1, 0])
    step('extrude', edges=states[-1]['faces'][7]['v'][:2], by=[0, 0, 1])
    step('split_edge', edges=states[-1]['faces'][0]['v'][:2], t=0.25)
    step('loop_cut', edges=states[-1]['faces'][2]['v'][:2], t=0.5)
    step('split_face', faces=[7], verts=[states[-1]['faces'][7]['v'][0], states[-1]['faces'][7]['v'][2]])
    step('poke', faces=[8], at=[
        sum(states[-1]['points'][v][k] for v in states[-1]['faces'][8]['v']) / len(states[-1]['faces'][8]['v'])
        for k in range(3)])
    step('subdivide', faces=[0], cuts=2)
    step('flip', faces=[0])
    step('double_sided', faces=[0], on=True)
    step('split_faces', faces=[1])
    step('split_points', verts=[states[-1]['faces'][0]['v'][0]])
    step('weld', distance=0.001)
    step('merge', verts=states[-1]['faces'][0]['v'][:2])
    step('mirror', faces=[0, 1, 2], along='x')
    step('set_texture', faces=[0, 1, 2, 3], **texture)
    step('paint', faces=[4])
    step('uv_planar', faces=[0, 1, 2, 3], density=64)
    step('uv_fit', faces=[1], lo=[0, 0], hi=[0.5, 0.5])
    step('uv_transform', faces=[1], shift=[0.25, 0], turns=1, mirror_u=True)
    # The same actions as the buttons of the Textures panel, on the faces selected in the window.
    e.tool('mesh_edit', key=key, part='faces', faces=[1])
    for op, arguments in (('uv_move', {'texels': [8, 4]}), ('uv_stretch', {'times': [2, 1]}), ('uv_wider', {}),
                          ('uv_taller', {}), ('uv_narrower', {}), ('uv_lower', {}), ('uv_turn', {}),
                          ('uv_mirror_u', {}), ('uv_mirror_v', {}), ('uv_box', {'box': [0, 0, 32, 32]}),
                          ('uv_repeat', {'count': [2, 2]}), ('uv_reset', {})):
        step(op, faces=[1], **arguments)
    step('delete', faces=[len(states[-1]['faces']) - 1])

    # Undone to the first state and done again to the last, every state between the same.
    for i in range(len(states) - 2, -1, -1):
        e.op('undo')
        same(shape(e), states[i], 'undo to state %d' % i)
    for i in range(1, len(states)):
        e.op('redo')
        same(shape(e), states[i], 'redo to state %d' % i)
    check(e.ask('mesh_op', op='redo')[1], 'something is left to redo')

    # Between meshes: a part away, back in, cut, copied, renamed.
    e.tool('mesh_clip', op='separate', key=key, faces=[0, 1], name='part')
    part = next(k for k, item in e.things().items() if item['file'].endswith('/part.glb'))
    leave(e)
    e.tool('mesh_clip', op='join', keys=[key, part], main=key)
    check(part not in e.things(), 'the joined model is still there')
    e.tool('mesh_clip', op='copy', key=key, faces=[0, 1, 2])
    e.tool('mesh_clip', op='paste', at=[60, 0, 40])
    pasted = next(k for k in e.things() if k != key)
    e.tool('mesh_clip', op='rename', key=pasted, name='tidy')
    check(e.things()[pasted]['file'].endswith('/tidy.glb'), 'the mesh did not take its new name')
    copies = e.tool('duplicate', keys=[key], offset=[0, 0, 40])['keys']
    e.tool('make_unique', keys=copies, name='own')
    e.tool('mesh_clip', op='crop_plane', key=copies[0], point=[41, 0, 40], normal=[1, 0, 0])
    sound(e, copies[0])
    e.tool('set_transform', key=copies[0], rotation=[0, 45, 0], scale=1.5)
    e.tool('mirror', keys=copies, axis='z')
    leave(e)

    things = e.things()
    meshes = {k: shape(e, k) for k in things}
    e.tool('save')
    check(not e.scene()['unsaved'], 'saved and still marked unsaved')
    files = e.files()
    for name in ('room', 'tidy', 'own'):
        for end in ('.glb', '.mesh.json'):
            check('convert/models/editor_check/%s%s' % (name, end) in files, 'no file %s%s' % (name, end))
    check(e.tool('save')['result'] == 'nothing to save', 'a second save wrote something')
    e.stop()
    e.start()
    same(e.things(), things, 'the things after a restart')
    for k, mesh in meshes.items():
        same(shape(e, k), mesh, 'the mesh of %s after a restart' % k)
    e.tool('translate', keys=[key], delta=[1, 0, 0])
    e.tool('undo')
    e.tool('save')
    same(sorted(e.files()), sorted(files), 'the files after a restart and a save')
    check(e.files() == files, 'a save after a restart changed the files')


def map_things(e):
    """Collision, cameras, rooms, events and the game's models: edits, undo, copies, another map, save, backups."""
    states = [e.scene()]

    def step(name, **arguments):
        answer = e.tool(name, **arguments)
        now = e.scene()
        check(now['undo_steps'] == states[-1]['undo_steps'] + 1, '%s made %d steps'
              % (name, now['undo_steps'] - states[-1]['undo_steps']))
        states.append(now)
        return answer

    floor = step('add_floor', a=[40, 40], b=[46, 44], y=0)['keys'][0]
    step('set_number', key=floor, field='ground', value=8)
    wall = step('add_wall', points=[[40, 40], [46, 40], [46, 44]], top=-2.5)['keys'][0]
    step('set_points', key=wall, points=[[40, 40], [46, 40], [46, 44], [40, 44]])
    room = step('add_room', zone=[[40, 40], [46, 44]], room=5)['keys'][0]
    camera = step('add_camera', zone=[[40, 40], [46, 44]], position=[43, -4, 38], look_at=[43, -1, 42])['keys'][0]
    step('set_triple', key=camera, field='look_at', value=[43, -1, 43])
    step('add_camera_zone', zone=[[50, 40], [56, 44]], preset='street', ground=0)
    step('add_event', at=[43, 42], half=1)
    models = e.tool('list_models', limit=40)['models']
    name = next(m for m in models if m.count('/') == 1)
    model = step('place_model', map=e.map, model=name, position=[43, 0, 42])['keys'][0]
    step('set_transform', key=model, position=[44, 0, 42], rotation=[0, 30, 0])
    step('scale', keys=[model], factor=1.5)
    step('mirror', keys=[model, floor, wall, room], axis='x')
    step('rotate', keys=[floor, wall, model], degrees=30)
    step('translate', keys=[floor, wall, room, camera, model], delta=[1, 0, -1])
    step('duplicate', keys=[model, wall], offset=[8, 0, 0])
    step('delete', keys=[wall])
    for i in range(len(states) - 2, -1, -1):
        e.tool('undo')
        same(e.things(), {item['key']: item for item in states[i]['items']}, 'undo to state %d' % i)
    check(not e.scene()['unsaved'], 'everything is taken back and still marked unsaved')
    for i in range(1, len(states)):
        e.tool('redo')
        same(e.things(), {item['key']: item for item in states[i]['items']}, 'redo to state %d' % i)

    # Refused, and nothing of it is a step.
    steps = e.scene()['undo_steps']
    e.refused('add_floor', a=[1, 1], b=[1, 5], y=0)
    e.refused('add_room', zone=[[0, 0], [2, 2]], room=300)
    e.refused('set_number', key=floor, field='ground', value=40)
    e.refused('set_number', key=floor, field='no_such_key', value=1)
    e.refused('set_transform', key=model, scale=0.00001)
    e.refused('set_transform', key='model:nobody', position=[0, 0, 0])
    e.refused('open_map', map='nowhere')
    check(e.scene()['undo_steps'] == steps, 'a refused edit is a step')

    things = e.things()
    e.tool('copy', keys=[floor, model])
    e.tool('save')
    files = e.files()
    names = {'world_objects', 'mod_collision', 'mod_cameras', 'rooms', 'mod_events'}
    for name in names:
        check('maps/%s/%s.json' % (e.map, name) in files, 'no %s.json' % name)
    other = 'map0_s02'
    e.tool('open_map', map=other)
    check(not e.things() and not e.scene()['selection'], 'the other map shows things of the first')
    pasted = e.tool('paste', position=[40, 0, 40])['keys']
    check(len(pasted) == 2, 'the clipboard held %d things on the other map' % len(pasted))
    e.tool('open_map', map=e.map)
    same(e.things(), things, 'the things after the way to another map and back')
    e.tool('save')
    check('maps/%s/mod_collision.json' % other in e.files(), 'what was made on the other map is not saved')

    # A backup goes back.
    e.tool('delete', keys=[floor])
    e.tool('save')
    check(floor not in e.things(), 'the floor is still there')
    backup = e.tool('list_backups')['backups'][0]
    check('maps/%s/mod_collision.json' % e.map in backup['files'], 'the save kept no copy: %s' % backup)
    e.tool('restore_backup', name=backup['name'])
    check(floor in e.things(), 'the backup did not bring the floor back')
    e.stop()
    e.start()
    same(e.things(), things, 'the things after a restart')
    check(e.tool('ground_at', **{'from': [things[floor]['position'][0], 0, things[floor]['position'][2]]}),
          'no answer about the ground')


def window(e):
    """The window itself: every panel, every tool, shapes by clicks, keys, a name typed, the view."""
    e.console('editorpanel all off', frames=3)
    for panel in PANELS:
        said = e.console('editorpanel mapedit.%s on' % panel, frames=4)
        check(not said, 'panel %s: %s' % (panel, said))
    e.console('editorpanel all on', frames=8)
    e.console('editorlayout use Default', frames=4)
    for tool in TOOLS:
        check(e.tool('set_tool', tool=tool)['result'], 'the tool %s says nothing' % tool)
        e.frames(1)
    # The panels again with a mesh open, and with each kind of its parts selected.
    key = new_mesh(e, 'box', [30, 0, 30])
    for part, chosen in (('faces', {'faces': [0]}), ('edges', {'edges': [0, 1]}), ('points', {'verts': [0, 1]})):
        e.tool('mesh_edit', key=key, part=part, **chosen)
        for panel in ('mesh', 'textures', 'inspector', 'collision'):
            e.console('editorpanel mapedit.%s on' % panel, frames=3)
    for tool in TOOLS:
        e.tool('set_tool', tool=tool)
        e.frames(1)
    leave(e)
    undo_all(e)
    check(not e.things(), 'undone and not empty')

    # Shapes and collision by clicks on the world, the panels out of the way.
    e.console('editorpanel all off', frames=2)
    e.tool('set_view_options', grid=True, snap=True, step=0.25)
    e.tool('set_camera', position=[30, -15, 30], look_at=[30, 0, 31])
    for tool in ('add_quad', 'add_box', 'add_stairs'):
        e.tool('set_tool', tool=tool)
        e.console('editormouse clickw 29 0 29', frames=12)
        check(len(e.things()) == 1, '%s: a click made %d models' % (tool, len(e.things())))
        sound(e, next(iter(e.things())))
        e.key('escape')
        leave(e)
        undo_all(e)
    e.tool('set_tool', tool='collision_wall')
    for place in ('29 0 29', '31 0 29', '31 0 32'):
        e.console('editormouse clickw ' + place, frames=22)
    e.tool('finish_shape')
    walls = list(e.things().values())
    check(len(walls) == 1 and len(walls[0]['points']) == 3, 'a wall of three clicks came out as %s' % walls)
    undo_all(e)

    # One thing waits for a click: what is chosen last ends the one before it.
    models = [m for m in e.tool('list_models', limit=40)['models'] if m.count('/') == 1][:2]
    click = 'editormouse clickw 29 0 29'

    def one_click(what, kind, model=None):
        e.console('editorpanel all off', frames=2)  # the model viewer opens with a choice
        e.console(click, frames=12)
        made = list(e.things().values())
        check(len(made) == 1 and made[0]['kind'] == kind, '%s: a click made %s' % (what, made))
        check(model is None or model.split('/')[1] in str(made[0]), '%s: a click made %s' % (what, made))
        undo_all(e)
        e.key('escape')
    e.tool('set_tool', tool='add_quad')
    e.tool('choose_model', model=models[0], place=True)
    one_click('a model after Add quad', 'model', models[0])
    e.tool('choose_model', model=models[0], place=True)
    e.tool('choose_model', model=models[1])
    one_click('another model chosen', 'model', models[1])
    e.tool('choose_model', model=models[0], place=True)
    e.tool('create', kind='event')
    one_click('an event after a model', 'event')
    e.tool('create', kind='camera_zone')
    e.tool('choose_model', model=models[0], place=True)
    one_click('a model after a camera zone', 'model', models[0])
    e.tool('create', kind='weather_zone')
    e.tool('set_tool', tool='add_quad')
    e.console(click, frames=12)
    check([t['kind'] for t in e.things().values()] == ['model'], 'Add quad after a weather zone: %s' % e.things())
    leave(e)
    undo_all(e)
    key = new_mesh(e, 'open', [30, 0, 30])
    e.tool('mesh_edit', key=key, part='faces', faces=[0])
    e.tool('choose_model', model=models[0], place=True)
    e.console('editorpanel all off', frames=2)
    e.console(click, frames=12)
    check(len(e.things()) == 2, 'a model with a mesh open: %s' % list(e.things()))
    undo_all(e)
    for start in (('set_tool', {'tool': 'add_quad'}), ('create', {'kind': 'event'})):
        e.tool(start[0], **start[1])
        e.tool('choose_model', model=models[0])
        e.console('editorpanel all off', frames=2)
        e.console(click, frames=12)
        check(not e.things(), 'a model chosen and not placed, and a click made %s' % list(e.things()))
    e.console('editorpanel all off', frames=2)

    # The model viewer: turns by itself, a drag turns it and holds it, another model turns again.
    def viewer():
        words = e.console('editormodel state')[-1].split()
        yaw, pitch, zoom, turning, x, y = map(float, words[:6])
        return yaw, pitch, zoom, bool(turning), x, y

    def chosen():
        words = e.console('editormodel state')[-1].split()
        return words[8], ' '.join(words[6:8])
    e.console('editormodel chara Harry', frames=20)
    first = viewer()
    e.frames(5)
    then = viewer()
    check(first[3] and first[0] != then[0], 'the model does not turn: %s, %s' % (first, then))
    x, y = then[4:]
    e.console('editormouse drag %f %f %f %f' % (x, y, x + 0.05, y + 0.05), frames=25)
    held = viewer()
    e.frames(5)
    check(not held[3] and viewer() == held, 'a drag did not hold the model: %s, %s' % (held, viewer()))
    check(held[1] != then[1], 'a drag did not tilt the model')
    e.console('editormouse wheel %f %f 1' % (x, y), frames=6)
    check(viewer()[2] > held[2], 'the wheel did not zoom')
    e.console('editormodel chara Cybil', frames=5)
    check(viewer()[3], 'another model does not turn')
    # The arrows walk its list.
    first = sorted(p.parent.name for p in (e.build / 'gamedata' / 'chara').glob('*/character.json'))[0]
    e.console('editormodel chara ' + first, frames=5)
    name, row = chosen()
    e.console('editormouse click ' + row, frames=8)
    walked = [name]
    for key in ('down', 'down', 'up'):
        e.key(key)
        walked.append(chosen()[0])
    check(len(set(walked[:3])) == 3 and walked[3] == walked[1], 'the arrows walked the list %s' % walked)
    e.console('editorpanel all off', frames=2)

    # Keys.
    key = new_mesh(e, 'keys', [30, 0, 30])
    leave(e)
    e.tool('select', keys=[key])
    e.key('ctrl+d')
    check(len(e.things()) == 2, 'Ctrl+D made no copy')
    e.key('ctrl+z')
    check(len(e.things()) == 1, 'Ctrl+Z did not take the copy back')
    e.key('ctrl+y')
    check(len(e.things()) == 2, 'Ctrl+Y did not bring the copy back')
    e.key('ctrl+a')
    check(len(e.scene()['selection']) == 2, 'Ctrl+A selected %s' % e.scene()['selection'])
    e.key('delete')
    check(not e.things() and not e.scene()['selection'], 'Delete left something')
    e.key('ctrl+z')
    check(len(e.things()) == 2, 'one Ctrl+Z did not bring both back')
    e.tool('delete', keys=[k for k in e.things() if k != key])
    e.tool('select', keys=[key])
    e.key('tab')
    check(e.mesh()['key'] == key, 'Tab did not open the mesh')
    e.key('ctrl+a')
    check(len(e.mesh()['selected']['faces']) == 6, 'Ctrl+A in the mesh selected %s' % e.mesh()['selected'])
    e.key('tab')
    check(e.ask('mesh_get')[1], 'Tab did not leave the mesh')
    # Letters that are typed are no keys of a tool; the name is taken with Enter.
    e.console('editorpanel mapedit.scene on', frames=5)
    e.tool('select', keys=[key])
    e.key('f2')
    e.console('editortype mdg12', frames=5)
    check(list(e.things()) == [key], 'a typed letter worked as a key')
    e.key('enter')
    check('model:mdg12' in e.things(), 'F2, a name and Enter gave %s' % list(e.things()))
    picture = e.tool('screenshot', ui=True)
    check(picture is not None and (e.mod / '.editor_work' / 'view.png').stat().st_size > 10000, 'no picture')


def fresh(e):
    """Nothing of the mod on the map, whatever the last check left."""
    leave(e)
    undo_all(e)
    check(not e.things(), 'undone and not empty: %s' % list(e.things()))


def undo(e):
    """One undo list over the map and every mesh: its order, whole actions, the selection, other maps."""
    # A mesh made by pasting faces goes with its first step.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.tool('mesh_clip', op='copy', key=key, faces=[0, 1])
    e.tool('mesh_clip', op='paste', at=[10, 0, 10])
    pasted = next(k for k in e.things() if k != key)
    e.tool('mesh_edit', key=pasted, part='faces')
    e.tool('undo')
    check(pasted not in e.things(), 'the undo left a model without faces')
    e.tool('redo')
    check(len(shape(e, pasted)['faces']) == 2, 'the redo did not bring the pasted faces')
    fresh(e)

    # Undone inside the mesh, done again outside.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.op('add_box', at=[5, 0, 0], size=BOX)
    e.tool('mesh_clip', op='separate', key=key, faces=[6, 7, 8, 9, 10, 11], name='part')
    wanted = {k: shape(e, k) for k in e.things()}
    undo_all(e)
    leave(e)
    while e.ask('redo')[1] is None:
        pass
    same({k: shape(e, k) for k in e.things()}, wanted, 'undone and done again')
    fresh(e)

    # The map's step before the mesh's, with the mesh open; a mesh's own undo takes only what is its own.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.tool('add_floor', a=[0, 0], b=[2, 2], y=0)
    check('add ' in e.refused('mesh_op', op='undo', key=key), 'the mesh undid a step of the map')
    e.tool('undo')
    check(list(e.things()) == [key], 'the last step was the floor, and it is still there')
    e.op('undo', key=key)
    check(not shape(e, key)['faces'], 'the box is still there')
    fresh(e)

    # Every kind of action after another, to the start and back.
    key = new_mesh(e, 'walk', [0, 0, 0])
    e.tool('add_wall', points=[[0, 0], [3, 0]], top=-2)
    states = []

    def state():
        return {'things': e.things(), 'meshes': {k: shape(e, k) for k in e.things() if k.startswith('model:')}}

    def step(run):
        before = e.scene()['undo_steps']
        run()
        check(e.scene()['undo_steps'] == before + 1, 'an action made %d steps' % (e.scene()['undo_steps'] - before))
        states.append(state())

    step(lambda: e.op('add_box', key=key, at=[5, 0, 0], size=BOX))
    step(lambda: e.tool('mesh_clip', op='separate', key=key, faces=[0, 1, 2], name='away'))
    other = next(k for k, item in e.things().items() if item.get('file', '').endswith('/away.glb'))
    step(lambda: e.tool('translate', keys=[other], delta=[0, 0, 4]))
    step(lambda: e.op('flip', key=other, faces=[0]))
    step(lambda: e.tool('mesh_clip', op='rename', key=other, name='renamed'))
    step(lambda: e.tool('duplicate', keys=[other], offset=[3, 0, 0]))
    copy = next(k for k in e.things() if k not in (key, other) and k.startswith('model:'))
    step(lambda: e.tool('make_unique', keys=[copy], name='own'))
    step(lambda: e.tool('mirror', keys=[copy], axis='x'))
    step(lambda: e.tool('mesh_clip', op='merge_into', key=other, faces=[0], target=key))
    step(lambda: e.tool('mesh_clip', op='join', keys=[key, copy], main=key))
    step(lambda: e.tool('delete', keys=[key]))
    for i in range(len(states) - 2, -1, -1):
        e.tool('undo')
        same(state(), states[i], 'undo to state %d' % i)
    for i in range(1, len(states)):
        e.tool('redo')
        same(state(), states[i], 'redo to state %d' % i)
    # A deleted mesh that was never saved keeps its name: the undo brings it back whole.
    e.tool('undo')
    whole = shape(e, key)
    e.tool('delete', keys=[key])
    new_mesh(e, 'walk', [20, 0, 0])
    e.tool('undo')
    e.tool('undo')
    e.tool('undo')
    same(shape(e, key), whole, 'the deleted mesh')
    fresh(e)

    # A piece of the game replaced by a copy is one action.
    piece = e.tool('list_pieces', limit=1)['pieces'][0]['key']
    e.tool('hide_piece', key=piece, copy=True)
    check(len(e.things()) == 2, 'no copy and hidden piece: %s' % list(e.things()))
    e.tool('undo')
    check(not e.things(), 'one undo left %s' % list(e.things()))

    # What changes nothing is no step.
    key = new_mesh(e, 'box', [0, 0, 0])
    steps = e.scene()['undo_steps']
    e.refused('mesh_op', op='flip')
    e.refused('mesh_op', op='uv_fit')
    e.refused('mesh_op', op='add_box', size=[0, 0, 0])
    check(e.op('weld', distance=0.001)['changed'] is False, 'a weld of nothing says it changed something')
    check(e.op('translate', faces=[0], by=[0, 0, 0])['changed'] is False, 'a move by nothing says it moved')
    check(e.scene()['undo_steps'] == steps, 'an action that changed nothing is a step')
    e.tool('mesh_edit', key=key, part='faces', faces=[1, 2])
    second = e.tool('mesh_new', position=[9, 0, 0], name='second')['key']
    e.tool('mesh_edit', key=key, part='faces', faces=[1, 2])
    e.op('add_box', key=second, at=[0, 0, 0], size=BOX)
    check(e.mesh()['selected']['faces'] == [1, 2], 'a change of another mesh dropped the selection')
    fresh(e)

    # A thing that is gone is not selected.
    e.tool('set_camera', position=[30, -15, 30], look_at=[30, 0, 31])
    e.console('editorpanel all off')
    e.tool('set_tool', tool='add_quad')
    e.console('editormouse clickw 29 0 29', frames=12)
    fresh(e)
    check(not e.scene()['selection'], 'the selection holds %s, which is gone' % e.scene()['selection'])

    # A step on another map comes in its turn, and its label says so.
    e.tool('add_floor', a=[0, 0], b=[2, 2], y=0)
    first = e.map
    e.tool('open_map', map='map0_s02')
    e.tool('add_floor', a=[5, 5], b=[7, 7], y=0)
    e.tool('undo')
    said = e.tool('undo')['result']
    check(first in said, 'the undo of a step on %s says "%s"' % (first, said))
    e.tool('open_map', map=first)
    check(not e.things(), 'the floor of the first map is still there')


def cameras(e):
    """The tools of the selected camera: each by name, the arrows and rings in the picture, the flight, zones by clicks."""
    def near(got, wanted, what, by=0.02):
        got, wanted = (v if isinstance(v, list) else [v] for v in (got, wanted))
        check(all(abs(a - b) <= by for a, b in zip(got, wanted)), '%s: %s, not %s' % (what, got, wanted))

    def tool(key, do, **arguments):
        steps = e.scene()['undo_steps']
        answer = e.tool('camera_tool', key=key, do=do, **arguments)
        answer['steps'] = e.scene()['undo_steps'] - steps
        return answer

    zone = [[28, 28], [34, 34]]
    shot = e.tool('add_camera_zone', zone=zone, preset='shot', ground=0)['keys'][0]
    tool(shot, 'place', point=[31, -2, 27])
    near(tool(shot, 'turn', value=45)['turn'], 45, 'turn of a shot', 0.8)
    near(tool(shot, 'tilt', value=-30)['tilt'], -30, 'tilt of a shot', 0.8)
    done = tool(shot, 'level')
    near([done['tilt'], done['turn']], [0, 45], 'level', 0.8)
    check(done['steps'] == 1, 'level is %d steps' % done['steps'])
    near(tool(shot, 'turn_by', value=90)['turn'], 135, 'turn_by', 0.8)
    near(tool(shot, 'look_at', point=[31, -2, 40])['turn'], 0, 'look_at', 0.8)
    near(tool(shot, 'raise', value=1)['place'], [31, -3, 27], 'raise', 0.07)
    e.refused('camera_tool', key=shot, do='lens', value=50)
    tool(shot, 'turn', value=20)
    done = tool(shot, 'exact')
    check(done['steps'] == 1 and '"fixed"' in done['record'], 'exact: %s' % done)
    near([done['turn'], *done['place']], [20, 31, -3, 27], 'exact keeps the shot', 0.8)
    near(tool(shot, 'turn', value=33.3)['turn'], 33.3, 'an exact turn')
    near(tool(shot, 'tilt', value=-12.5)['tilt'], -12.5, 'an exact tilt')
    near(tool(shot, 'lens', value=50)['projection'], 343, 'lens', 1)
    done = tool(shot, 'place', point=[30, -2, 26])
    near([done['turn'], done['tilt']], [33.3, -12.5], 'a moved camera keeps its angle')

    # A camera that looks at the character keeps doing so when it is only moved.
    follows = e.tool('add_camera_zone', zone=[[40, 28], [46, 34]], preset='shot', ground=0)['keys'][0]
    e.tool('set_camera_zone', key=follows, behaviour='still')
    check('look_at' not in tool(follows, 'place', point=[43, -2, 27])['record'], 'a move gave the camera a point')
    check('look_at' in tool(follows, 'turn', value=10)['record'], 'a turn is not written')
    tool(shot, 'copy')
    done = tool(follows, 'paste')
    near([done['turn'], *done['place']], [33.3, 30, -2, 26], 'paste')

    rail = e.tool('add_camera_zone', zone=[[50, 28], [56, 32]], preset='rail', ground=0)['keys'][0]
    for do, flat in (('rail_z', 0), ('rail_x', 2), ('rail_point', 0)):
        box = json.loads(tool(rail, do)['record'])['road_area']
        check(box[flat] == box[flat + 1], '%s: %s' % (do, box))
    path = e.tool('add_camera_zone', zone=[[60, 28], [66, 32]], preset='rail', ground=0)['keys'][0]
    e.tool('set_camera_zone', key=path, behaviour='curve')
    points = json.loads(tool(path, 'raise', value=0.5)['record'])['points']
    check(json.loads(tool(path, 'reverse')['record'])['points'] == points[::-1], 'reverse')
    check(len(json.loads(tool(path, 'extend')['record'])['points']) == len(points) + 1, 'extend')
    line = json.loads(tool(path, 'straighten')['record'])['points']
    a, b, c = line[0], line[1], line[-1]
    near((b[0] - a[0]) * (c[2] - a[2]), (b[2] - a[2]) * (c[0] - a[0]), 'straighten', 0.05)

    # In the picture: an arrow moves the camera and not its ground, a ring turns it; each drag is one step.
    e.console('editorpanel all off', frames=3)
    tool(shot, 'place', point=[30, -2, 26])
    tool(shot, 'turn', value=0)
    tool(shot, 'level')
    e.tool('set_view_options', snap=False)
    e.tool('set_camera', position=[30, -8, 18], look_at=[30, -2, 26])
    e.tool('select', keys=[shot])
    ground = e.things()[shot]['points']
    far = 10 * 0.14
    e.tool('set_tool', tool='move')
    steps = e.scene()['undo_steps']
    e.console('editormouse dragw %f -2 26 %f -2 26' % (30 + far, 32 + far), frames=24)
    now = e.tool('camera_tool', key=shot, do='see')
    check(e.scene()['undo_steps'] == steps + 1, 'the arrow made %d steps' % (e.scene()['undo_steps'] - steps))
    near([*now['place'], now['turn']], [32, -2, 26, 0], 'the arrow', 0.15)
    check(e.things()[shot]['points'] == ground, 'the arrow moved the ground')
    e.tool('undo')
    e.tool('set_camera', position=[30, -8, 18], look_at=[30, -2, 26])
    e.tool('set_tool', tool='rotate')
    e.console('editormouse dragw 30 -2 %f %f -2 26' % (26 + far, 30 + far), frames=24)
    now = e.tool('camera_tool', key=shot, do='see')
    near([*now['place'], now['turn']], [30, -2, 26, 90], 'the ring', 3)
    check(e.things()[shot]['points'] == ground, 'the ring turned the ground')

    # The ground of a camera zone by its corner: the opposite corner and the camera stay, one step.
    e.tool('set_tool', tool='select')
    e.tool('set_camera', position=[31, -18, 30], look_at=[31, 0, 31])
    place = e.tool('camera_tool', key=shot, do='see')['place']
    steps = e.scene()['undo_steps']
    e.console('editormouse dragw 34 0 34 36 0 37', frames=24)
    xs, zs = (sorted(p[k] for p in e.things()[shot]['points']) for k in (0, 1))
    near([xs[0], xs[-1], zs[0], zs[-1]], [28, 36, 28, 37], 'the zone by its corner', 0.3)
    check(e.scene()['undo_steps'] == steps + 1, 'the corner made %d steps' % (e.scene()['undo_steps'] - steps))
    near(e.tool('camera_tool', key=shot, do='see')['place'], place, 'the corner and the camera')
    e.tool('undo')
    check(e.things()[shot]['points'] == ground, 'the corner is not undone')

    # The flight: the camera goes with the view; Esc takes all of it back, Enter keeps it.
    for key, wanted in (('escape', [30, -2, 26]), ('enter', [27, -3, 25])):
        before = e.tool('camera_tool', key=shot, do='copy')['record']
        e.tool('camera_tool', key=shot, do='fly')
        e.frames(3)
        e.tool('set_camera', position=[27, -3, 25], look_at=[27, -3, 35])
        e.frames(4)
        near(e.tool('camera_tool', key=shot, do='copy')['place'], [27, -3, 25], 'the flight')
        e.key(key)
        now = e.tool('camera_tool', key=shot, do='copy')
        near(now['place'], wanted, 'the flight and ' + key)
        check(key == 'enter' or now['record'] == before, 'Esc left %s' % now['record'])
        e.tool('set_camera', position=[20, -5, 20], look_at=[30, 0, 30])
        e.frames(3)
        near(e.tool('camera_tool', key=shot, do='copy')['place'], wanted, 'the view after ' + key)

    # A zone by clicks: a second corner on the line of the first is asked again, and the next one is taken.
    e.tool('set_camera', position=[31, -15, 26], look_at=[31, 0, 31])
    count = len(e.things())
    e.tool('create', kind='camera_zone')
    for place in ('29 0 29', '32 0 29', '33 0 33'):
        e.console('editormouse clickw ' + place, frames=22)
    e.key('enter')
    e.frames(4)
    made = [t for t in e.things().values() if t['kind'] == 'camera'][-1]
    check(len(e.things()) == count + 1, 'three clicks made %d zones' % (len(e.things()) - count))
    near([abs(made['points'][0][k] - made['points'][1][k]) for k in (0, 1)], [4, 4], 'the zone', 0.3)

    # A held shot does not run out.
    e.tool('preview_camera', key=shot)
    e.console('editorpanel mapedit.cameras on', frames=10)
    undo_all(e)
    check(not e.things(), 'undone and not empty')


def work(e):
    """Nothing made is lost: saves, backups, mods, meshes several models draw; the keys and what is refused."""
    # A mesh without faces waits, everything else is saved.
    empty = e.tool('mesh_new', position=[0, 0, 0], name='empty')['key']
    e.tool('add_floor', a=[0, 0], b=[2, 2], y=0)
    said = e.tool('save')['result']
    check('mod_collision.json' in said and 'empty.glb has no faces' in said, 'the save says "%s"' % said)
    check('world_objects.json' not in said and e.scene()['unsaved'], 'the empty mesh is not told as unsaved')
    e.op('add_box', key=empty, at=[0, 0, 0], size=BOX)
    e.tool('save')
    check(not e.scene()['unsaved'] and 'convert/models/editor_check/empty.glb' in e.files(), 'the mesh is not saved')
    e.op('flip', key=empty, faces=[0])
    check(e.scene()['unsaved'], 'get_scene says nothing is unsaved')
    e.tool('undo')
    check(not e.scene()['unsaved'], 'back at what was saved and marked unsaved')
    e.refused('mesh_clip', op='crop_box', key=empty, lo=[50, 0, 50], hi=[51, 1, 51])
    check(len(shape(e, empty)['faces']) == 6, 'a refused crop changed the mesh')
    fresh(e)

    # Meshes that several models draw.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.op('translate', faces=[0], by=[0.5, 0, 0])
    leave(e)
    other = e.tool('duplicate', keys=[key], offset=[5, 0, 0])['keys'][0]
    before = e.tool('get_bounds', keys=[key])
    e.tool('mirror', keys=[other], axis='x')
    same(e.tool('get_bounds', keys=[key]), before, 'the copy that was not mirrored')
    e.tool('undo')
    check(e.things()[other]['file'] == e.things()[key]['file'], 'one undo did not take the mirror back')
    target = new_mesh(e, 'target', [0, 0, 8])
    leave(e)
    e.tool('mesh_clip', op='merge_into', key=key, all=True, target=target)
    check(key not in e.things() and len(shape(e, other)['faces']) == 6, 'the other copy lost its faces')
    fresh(e)

    # Refused, with the reason.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.refused('mesh_edit', key=key, part='faces', faces=[9999])
    e.refused('mesh_edit', key=key, part='points', verts=[-1])
    e.refused('mesh_edit', key=key, part='edges', edges=[0, 6666])
    check(not any(e.mesh()['selected'].values()), 'what is not there is selected')
    e.refused('mesh_op', op='uv_move', faces=[0], texels=[1e300, 0])
    e.refused('mesh_op', op='add_box', at=[1e200, 0, 0])
    e.refused('mirror', keys=[key], axis='q')
    e.refused('place_model', file='editor_check/nothing.glb', position=[0, 0, 0])
    e.refused('add_wall', points=[[0, 0], [0, 0]], top=-2)
    e.refused('finish_shape')
    check('weld' in e.refused('set_tool', tool='no_such_tool'), 'the list of the tools is not whole')
    moved = e.tool('translate', keys=[key, 'model:nobody'], delta=[1, 0, 0])
    check(moved['keys'] == [key] and moved['not_found'] == ['model:nobody'], 'the move answers %s' % moved)
    check('no map' not in e.refused('place_model', map='map2_s02', model='no_such_model', position=[0, 0, 0]),
          'a map of the game is "no map"')
    for shown in (True, False):
        state = json.loads(e.tool('camera_view', show=shown)['state'])
        check(state['shown'] is shown, 'camera_view show=%s answers shown=%s' % (shown, state['shown']))
    leave(e)

    # Keys over the picture: a page is a room, F2 is a name.
    e.console('editorpanel all off', frames=3)
    e.key('pagedown')
    e.frames(60)
    check(e.scene()['map'] == e.map, 'PageDown went to the map %s' % e.scene()['map'])
    e.tool('select', keys=[key])
    e.key('f2')
    e.frames(4)
    check(e.scene()['editor_open'], 'F2 left the editor with a model selected')
    e.console('editortype named', frames=5)
    e.key('enter')
    check('model:named' in e.things(), 'F2, a name and Enter gave %s' % list(e.things()))
    fresh(e)

    # A mod is not left with unsaved work, and choosing the one that is edited changes nothing.
    key = new_mesh(e, 'box', [0, 0, 0])
    e.tool('choose_mod', mod='editor_check')
    check(key in e.things() and len(shape(e, key)['faces']) == 6, 'the unsaved work is gone without a word')
    e.refused('mods', action='new')
    check(key in e.things(), 'a refused new mod dropped the work')

    # A backup goes back into an open mesh too.
    e.tool('save')
    e.op('delete', key=key, faces=[0])
    e.refused('restore_backup', name='any')
    e.tool('save')
    e.tool('mesh_edit', key=key, part='faces')
    e.tool('restore_backup', name=e.tool('list_backups')['backups'][0]['name'])
    check(len(shape(e, key)['faces']) == 6, 'the restored mesh is not the one the editor holds')
    e.tool('mods', action='new', discard=True)
    check(e.scene()['mod'] == 'new_mod' and not e.things(), 'the new mod is not the one that is edited')


GROUPS = {'build': build, 'map': map_things, 'window': window, 'undo': undo, 'work': work, 'cameras': cameras}
