import json,os,subprocess,sys,tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as d:
    root=Path(d); logs=root/'logs'; settings=root/'settings.cfg'
    settings.write_text('nickname_hex '+ 'Тестер'.encode().hex()+'\n',encoding='ascii')
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(logs)}
    p=subprocess.run([sys.argv[1],'--world',str(root/'world'),'--settings',str(settings),'--smoke',str(root/'shot.ppm'),
                      '--smoke-seconds','5','--social-smoke'],env=env,capture_output=True,timeout=30)
    assert p.returncode==0,p.stderr.decode(errors='replace')
    assert b'SOCIAL SMOKE OK' in p.stdout,p.stdout
    client=list(logs.glob('client-*.jsonl'));server=list(logs.glob('server-*.jsonl'))
    assert len(client)==len(server)==1
    def read(path):return [json.loads(x) for x in path.read_text(encoding='utf-8').splitlines()]
    assert any(r.get('event')=='chat_received' and r.get('nickname')=='Тестер' and r.get('text')=='Привет' for r in read(client[0]))
    assert any(r.get('command')=='SOCIAL_CHAT Привет' for r in read(server[0]))
    print('Game T chat, Cyrillic nickname, received chat, TAB list and session logs passed')

with tempfile.TemporaryDirectory() as d:
    root=Path(d);logs=root/'logs';settings=root/'settings.cfg'
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(logs)}
    p=subprocess.run([sys.argv[1],'--world',str(root/'world'),'--settings',str(settings),'--smoke',str(root/'shot.ppm'),
                      '--smoke-seconds','5','--social-menu-smoke'],env=env,capture_output=True,timeout=30)
    assert p.returncode==0,p.stderr.decode(errors='replace')
    assert ('nickname_hex '+ 'Игрок'.encode().hex()) in settings.read_text(encoding='ascii')
    client=next(logs.glob('client-*.jsonl'))
    events=[json.loads(x) for x in client.read_text(encoding='utf-8').splitlines()]
    assert any(e.get('event')=='chat_received' and e.get('nickname')=='Игрок' and e.get('text')=='Привет' for e in events)
    print('Nickname menu editing, UTF-8 backspace and persistence passed')
