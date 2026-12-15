"""End-to-end verification against real rendered standalone game processes."""
import argparse,json,time,shutil
from pathlib import Path
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('run')
parser.add_argument('--skip-screenshots', action='store_true', help='Run the functional checks without waiting for offscreen screenshot capture')
args=parser.parse_args()
root=Path(__file__).resolve().parents[2];run=args.run
assert run.replace('_','').isalnum()
folder=root/'Saved/Rooms/Network'/run
report={'run_id':run,'screenshots':not args.skip_screenshots,'checks':{},'evidence':[],'passed':False}
def save(): (folder/'validation.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
def state(role):
    try:
        raw=(folder/(role+'-state.json')).read_bytes()
        return json.loads(raw.decode('utf-16' if raw.startswith((b'\xff\xfe',b'\xfe\xff')) else 'utf-8-sig'))
    except (OSError,ValueError):return {}
def wait(role,predicate,label,timeout=40):
    until=time.monotonic()+timeout
    while time.monotonic()<until:
        s=state(role)
        if s.get('run_failure') and label.endswith(('expedition_ready', 'expedition_ready_without_lobby_ui')):
            raise AssertionError(label+': '+s['run_failure'])
        if s and predicate(s):
            report['checks'][label]=True;report['evidence'].append({'check':label,'state':s});save();print('PASS '+label,flush=True);return s
        time.sleep(.25)
    raise AssertionError(label+': '+json.dumps(state(role),ensure_ascii=False))
def send(role,op,value='',field='',allow_error=False):
    p=folder/(role+'-command.json');old=json.loads(p.read_text()) if p.exists() else {}
    c={'id':old.get('id',0)+1,'op':op,'value':value,'field':field}
    temp=p.with_suffix('.tmp');temp.write_text(json.dumps(c));temp.replace(p)
    until=time.monotonic()+20
    while time.monotonic()<until:
        s=state(role)
        if s.get('last_id',-1)>=c['id']:
            if s.get('command_error') and not allow_error:raise AssertionError(s)
            return s
        time.sleep(.25)
    if op!='quit':raise TimeoutError(c)
def click(role,name,**kw):return send(role,'click',name,**kw)
def join(role,password):
    send(role,'input',password,'JoinPassword');click(role,'JoinRoomButton')
def open_join(role):click(role,'MultiplayerButton');click(role,'OpenJoinButton')
def snapshot(role,name):
    if args.skip_screenshots:
        return
    source=folder/(role+'-ui.png');before=source.stat().st_mtime_ns if source.exists() else 0
    send(role,'screenshot');until=time.monotonic()+20
    while time.monotonic()<until:
        if source.exists() and source.stat().st_mtime_ns>before:
            time.sleep(.5);shutil.copyfile(source,folder/(name+'.png'));return
        time.sleep(.25)
    raise TimeoutError('Screenshot '+name)
try:
    for role in ['host','guest','solo']:
        wait(role,lambda s:s['world']=='LoadMenu',role+'_loaded_save_page',60)
        send(role,'select','Room'+role.title(),field='Stander' if role=='guest' else 'Mage')
        wait(role,lambda s:s['world']=='L_Sanctuary' and s['page']==0 and s['has_pawn'],role+'_save_enters_sanctuary')
    snapshot('host','ModeSelection')
    click('solo','ReturnToSaveButton');wait('solo',lambda s:s['world']=='LoadMenu' and not s['widget'],'back_returns_to_save_selection')
    send('solo','select','RoomSolo')
    wait('solo',lambda s:s['world']=='L_Sanctuary' and s['page']==0 and s['has_pawn'],'reopened_selected_character')
    click('solo','SinglePlayerButton')
    wait('solo',lambda s:s['world']=='L_RoguelikeRun' and s['net_mode']==0 and s['has_pawn'] and not s['widget'] and
         s.get('generation_ready') and s.get('generation_participants')==1 and s.get('run_exploring'),
         'single_player_expedition_ready',120)
    click('host','MultiplayerButton');click('host','CreateRoomButton')
    h=wait('host',lambda s:s['world']=='RoomLobby' and s['is_owner'] and len(s['password'])==6,'host_creates_room_and_password')
    password=h['password'];open_join('guest')
    join('guest','bad');wait('guest',lambda s:bool(s['error']) and not s['busy'],'invalid_password_shows_dialog')
    click('guest','DismissRoomErrorButton');join('guest','Wrong999')
    wait('guest',lambda s:bool(s['error']) and not s['busy'],'wrong_password_search_is_retryable')
    snapshot('guest','JoinFailure');click('guest','DismissRoomErrorButton');join('guest',password)
    # The guest may replicate its own PlayerState before the host's. Verify ownership separately from order.
    wait('guest',lambda s:s['world']=='RoomLobby' and s.get('is_owner') is False and sorted(s['players'])==['RoomGuest','RoomHost'],'correct_password_joins_real_server')
    wait('host',lambda s:s['world']=='RoomLobby' and s.get('is_owner') and sorted(s['players'])==['RoomGuest','RoomHost'],'host_roster_replication')
    wait('host',lambda s:not s['start_button_enabled'],'host_waits_for_guest')
    click('guest','ReadyRoomButton')
    wait('host',lambda s:s['start_button_enabled'],'guest_ready_unlocks_host_start')
    wait('guest',lambda s:s['local_ready'],'ready_confirmation_visible_on_guest')
    click('guest','ReadyRoomButton')
    wait('host',lambda s:not s['start_button_enabled'],'guest_can_revoke_ready')
    denied=click('guest','StartRoomButton',allow_error=True);assert denied['command_error']
    report['checks']['guest_start_control_disabled']=True;save()
    snapshot('host','Lobby')
    send('solo','direct_join','127.0.0.1:7777?RoomPassword='+password)
    wait('solo',lambda s:s['world']=='L_Sanctuary' and '已满' in s['error'],'server_rejects_full_room')
    send('host','input','Room9876','NewRoomPassword');click('host','ChangePasswordButton')
    wait('guest',lambda s:s['password']=='Room9876','password_update_replicates')
    click('guest','LeaveRoomButton');wait('guest',lambda s:s['world']=='L_Sanctuary' and s['page']==0,'member_leave_returns_to_mode')
    wait('host',lambda s:s['players']==['RoomHost'],'departed_member_removed')
    send('solo','direct_join','127.0.0.1:7777?RoomPassword=Wrong999')
    wait('solo',lambda s:s['world']=='L_Sanctuary' and '密码错误' in s['error'],'server_rechecks_password_on_direct_connection')
    send('solo','direct_join','127.0.0.1:7777?RoomPassword=Room9876')
    wait('solo',lambda s:s['world']=='L_Sanctuary' and '版本不同' in s['error'],'server_rejects_missing_version_with_correct_password')
    open_join('guest');join('guest',password)
    wait('guest',lambda s:bool(s['error']) and not s['busy'],'old_password_no_longer_matches')
    click('guest','DismissRoomErrorButton');join('guest','Room9876')
    wait('guest',lambda s:s['world']=='RoomLobby' and len(s['players'])==2,'new_password_allows_rejoin')
    click('host','LeaveRoomButton');wait('host',lambda s:s['world']=='L_Sanctuary' and s['page']==0,'host_can_close_room')
    wait('guest',lambda s:s['world']=='L_Sanctuary' and bool(s['error']) and s['page']==0,'host_departure_returns_guest_with_dialog')
    click('guest','DismissRoomErrorButton');click('host','MultiplayerButton');click('host','CreateRoomButton')
    h=wait('host',lambda s:s['world']=='RoomLobby' and bool(s['password']),'host_can_recreate_after_close')
    open_join('guest');join('guest',h['password'])
    wait('guest',lambda s:s['world']=='RoomLobby' and len(s['players'])==2,'guest_can_join_recreated_room')
    wait('host',lambda s:len(s['players'])==2 and not s['start_button_enabled'],'new_lobby_requires_fresh_ready')
    click('guest','ReadyRoomButton')
    wait('host',lambda s:s['start_button_enabled'],'fresh_guest_confirmation')
    click('host','StartRoomButton')
    manifests=[]
    for role in ['host','guest']:
        arrived=wait(role,lambda s:s['world']=='L_RoguelikeRun' and s['has_pawn'] and s['local_stander']==(role=='guest') and not s['widget'] and
                     s['flow']=='Idle' and len(s['players'])==2 and s.get('generation_ready') and
                     s.get('generation_participants')==2 and s.get('run_exploring'),role+'_expedition_ready_without_lobby_ui',120)
        manifests.append(arrived['generation_digest'])
    assert manifests[0] and manifests[0]==manifests[1], manifests
    report['checks']['same_floor_on_both_processes']=True
    report['passed']=all(report['checks'].values());save();print('NETWORK_VALIDATION_PASSED '+str(len(report['checks'])),flush=True)
except Exception as e:
    report['error']=repr(e);save();print('NETWORK_VALIDATION_FAILED '+repr(e),flush=True);raise
finally:
    for role in ['guest','host','solo']:
        try:send(role,'quit')
        except Exception:pass
