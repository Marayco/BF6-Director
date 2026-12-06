import json, sys, re, textwrap, collections
T = json.load(open(sys.argv[1])); names = sorted(set(t['name'] for t in T)); mod = {t['name']: t['module'] for t in T}
open(sys.argv[1].replace('typemap.json', 'type_names.txt'), 'w').write('\n'.join(f"{mod[n]}\t{n}" for n in names))
for label, pat, skip in [
 ('free camera / spectator / photo', r'FreeCam|Spectat|Photo|Screenshot|DebugCam|EditorCam', r'ZZ'),
 ('record / replay / demo', r'Replay|Demo|Record|Playback|KillCam', r'ZZ'),
 ('spawn (client side + SP)', r'Spawn', r'^Server|UI|Loot|Deploy|Respawn'),
 ('vehicles / aircraft / strikes', r'Helicopter|Heli[A-Z]|Jet|Aircraft|Airplane|AirStrike|Airstrike|Artillery|CallIn|Bomb|Flyby|FlyBy|Strafe|Gunship|Paradrop|Parachute', r'UI'),
 ('emote / gesture / dialogue / face', r'Emote|Gesture|Dialog|Conversation|Facepos|LipSync|VoiceOver|Subtitle|Bark', r'UI'),
 ('AI orders / scripted AI / squads', r'Scripted|AIOrder|Squad(Order|Command|Manager|Follow)|Follow|Patrol|Formation|Waypoint|Cover|Surrender|Hostage|Civilian|Prisoner|Capture[A-Z]', r'UI|CapturePoint|Captured'),
 ('crowd / swarm', r'Crowd|Swarm', r'ZZ'),
 ('weather / time of day / lighting control', r'Weather|TimeOfDay|Sun[A-Z]|SkyC|Fog|LightEntity|SpotLight|PointLight|LocalLight', r'UI|Debug'),
 ('time control', r'TimeScale|SlowMo|Slomo|TimeDilat|Pause', r'UI'),
 ('SP / campaign', r'^(Client|Server)?(BF)?SP[A-Z]|Campaign|Encounter|Beat[A-Z]|Checkpoint|Cutscene|Cinematic|Mission', r'UI'),
]:
    hit = [n for n in names if re.search(pat, n) and not re.search(skip, n)]
    print(f"---- {label} ({len(hit)})"); print(textwrap.fill(' '.join(hit), 235)[:1900])
