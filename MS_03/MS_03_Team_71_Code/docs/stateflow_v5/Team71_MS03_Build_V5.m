function Team71_MS03_Build_V5()
% CSEN701 Team 71 -- firmware-aligned Milestone 3 Stateflow (V5).
% Builds a NEW Simulink/Stateflow .slx next to THIS script; never edits V4.
% Run in MATLAB Online with Simulink + Stateflow: Team71_MS03_Build_V5
%
% SOURCE OF TRUTH: MS_03 Team 71 src/logic/fsm.c, fsm.h,
%   supervisor_logic.c, task_supervisor.c, STATEFLOW_CROSSCHECK.md (2026-12-09).
% This is an interface/behavior MODEL, NOT a replacement for C/Pico firmware.
% Physical timing/current/homing/vision remain to be hardware validated.
%
% Event adapter convention (one accepted event per chart step):
%  0 none, 1 column accepted, 2 movement aligned, 3 Drop accepted,
%  4 drop OPEN complete, 6 drop CLOSED + counted,
%  8 Confirm accepted, 9 camera VALID (matching session/request),
% 10 camera INVALID (matching session/request; reset_request=true),
% 11 camera ERROR, 12 camera TIMEOUT, 13 Start Over accepted/requested,
% 14 reset OPEN complete, 16 reset CLOSED + counters cleared.
% 5 and 15 are RETIRED (hold times live inside FSM); 7 is RESERVED.
% No code in the real firmware uses a numeric `event_code` bus: the RTOS
% Supervisor uses typed queue messages/flags. This is a DIAGRAM ADAPTER.
%
% Firmware input assumptions:
%  homed: motor reports valid absolute position (MEVT_HOMED).
%  safety_fault: latched egFaults or FSM fault, propagated to supervisor.
%  safe_to_recover: fault bits clear AND both gates known closed.
%  column_allowed/drop_allowed: same guards in fsm.c; include homed.
%  reset_request: only INVALID (matching id) or allowed Start Over.
%  reset_is_loss: true on INVALID and false on voluntary/fault reset.
%  puzzle_completed: true ONLY after ninth successful CLOSE_DROP completion.
%
% In the chart, motor_stop_cmd/move_request/camera_request are ABSTRACT
% logical requests; real firmware sends one-shot RTOS messages/notifications.
% Gate-open outputs are desired logic levels, not measured servo positions.
%
% The diagram has all FIFTEEN firmware FSM states + FOUR visual containers.
% It intentionally does not invent extra FSM states (no ROUTE_START).
% Save before validation. Check model separately with Validate_V5.

model='MS_03_Team_71_Diagram_V5';
folder=fileparts(mfilename('fullpath'));
if isempty(folder),folder=pwd;end
path=fullfile(folder,[model '.slx']);
if exist(path,'file')
    error('V5 file already exists at %s. Move or rename it before rebuilding.',path);
end
if bdIsLoaded(model)
    error('The V5 model is already loaded; close it before running the builder.');
end

new_system(model);
add_block('sflib/Chart',[model '/GameSupervisor'],'Position',[220 125 620 485]);
root=sfroot;
chart=root.find('-isa','Stateflow.Chart','Path',[model '/GameSupervisor']);
assert(numel(chart)==1,'Expected one GameSupervisor chart');
chart=chart(1);
chart.ActionLanguage='MATLAB';

% --------- Inputs: the RTOS supervisor adapts typed messages to these -----
addData(chart,'event_code','Input','uint8','uint8(0)');
addData(chart,'column_id','Input','uint8','uint8(0)');
addData(chart,'column_allowed','Input','boolean','false');
addData(chart,'alignment_ok','Input','boolean','false');
addData(chart,'already_aligned','Input','boolean','false');
addData(chart,'drop_allowed','Input','boolean','false');
addData(chart,'puzzle_completed','Input','boolean','false');
addData(chart,'reset_request','Input','boolean','false');
addData(chart,'reset_is_loss','Input','boolean','false');
addData(chart,'safety_fault','Input','boolean','false');
addData(chart,'safe_to_recover','Input','boolean','false');
addData(chart,'homed','Input','boolean','false');

% --------- Logical outputs (for understanding interface, not GPIO) --------
addData(chart,'motor_stop_cmd','Output','boolean','false');
addData(chart,'move_request','Output','boolean','false');
addData(chart,'move_target_column','Output','uint8','uint8(0)');
addData(chart,'drop_gate_open_cmd','Output','boolean','false');
addData(chart,'reset_gate_open_cmd','Output','boolean','false');
addData(chart,'camera_request','Output','boolean','false');
addData(chart,'buzzer_pattern','Output','uint8','uint8(0)');
addData(chart,'fault_clear_request','Output','boolean','false');
addData(chart,'idle_active','Local','boolean','false');

% ===== TOP LEVEL: five meaningful stages / NOT extra firmware states =====
homing=makeState(chart,'HOMING',[72 100 232 155],sprintf([ ...
 'en: move_request = false;\n' ...
 '    camera_request = false;\n' ...
 '    drop_gate_open_cmd = false;\n' ...
 '    reset_gate_open_cmd = false;']));
playing=makeState(chart,'PLAYING',[445 100 248 155],'');
playing.IsSubchart=true; noPreview(playing);
validation=makeState(chart,'VALIDATION',[823 100 266 155],'');
validation.IsSubchart=true; noPreview(validation);
reset=makeState(chart,'RESET_CYCLE',[820 445 270 165],'');
reset.IsSubchart=true; noPreview(reset);
fault=makeState(chart,'FAULT',[440 445 252 165],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    move_request = false;\n' ...
 '    camera_request = false;\n' ...
 '    drop_gate_open_cmd = false;\n' ...
 '    reset_gate_open_cmd = false;\n' ...
 '    buzzer_pattern = uint8(3);\n' ...
 'du: buzzer_pattern = uint8(0);\n' ...
 '    fault_clear_request = (event_code == uint8(13) && safety_fault);\n' ...
 'ex: fault_clear_request = false;']));

defaults=cell(1,5);
defaults{1}=makeDefault(chart,homing,0);
makeLink(chart,homing,playing,'[homed && ~safety_fault]',3,9,[334 65 310 32],[]);
makeLink(chart,playing,validation,'[event_code == uint8(6) && puzzle_completed && ~safety_fault]',3,9,[703 65 360 32],[]);
makeLink(chart,validation,reset,'[reset_request && ~safety_fault]',6,12,[910 312 190 30],[]);
makeLink(chart,reset,playing,'[event_code == uint8(16) && homed && ~safety_fault]',10,6,[665 320 400 30],[685 348]);
makeLink(chart,reset,homing,'[event_code == uint8(16) && ~homed && ~safety_fault]',8,6,[130 673 390 32],[270 692]);
% Firmware re-enters HOMING on loss of position only while IDLE.
% While in READY it stays READY but refuses new column/drop requests.
makeLink(chart,playing,homing,'[~homed && idle_active && ~safety_fault]',9,3,[315 292 270 30],[369 283]);
makeLink(chart,fault,reset,'[event_code == uint8(13) && safe_to_recover && ~safety_fault]',3,9,[706 563 320 40],[]);
% Priority: independently latched safety conditions can interrupt any mode.
makeLink(chart,homing,fault,'[safety_fault]',6,9,[65 355 175 28],[314 362]);
makeLink(chart,playing,fault,'[safety_fault]',6,12,[444 342 195 28],[]);
makeLink(chart,validation,fault,'[safety_fault]',7,1,[800 367 190 28],[790 390]);
makeLink(chart,reset,fault,'[safety_fault]',8,4,[680 632 180 28],[754 657]);

% ===== PLAYING: original FSM states IDLE/MOVING/READY/DROP_* =====
idle=makeState(playing,'IDLE',[70 120 220 150],sprintf([ ...
 'en: idle_active = true;\n' ...
 '    motor_stop_cmd = true;\n' ...
 '    move_request = false;\n' ...
 '    drop_gate_open_cmd = false;\n' ...
 '    camera_request = false;\n' ...
 '    buzzer_pattern = uint8(0);\n' ...
 'ex: idle_active = false;']));
moving=makeState(playing,'MOVING',[438 120 220 150],sprintf([ ...
 'en: idle_active = false;\n' ...
 '    move_target_column = column_id;\n' ...
 '    move_request = true;\n' ...
 '    motor_stop_cmd = false;\n' ...
 'ex: move_request = false;']));
ready=makeState(playing,'READY',[810 120 220 150],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    move_request = false;']));
drop=makeState(playing,'DROP_CYCLE',[810 470 220 145],'');
drop.IsSubchart=true; noPreview(drop);
defaults{2}=makeDefault(playing,idle,0);
makeLink(playing,idle,moving,'[event_code == uint8(1) && column_allowed && homed]',3,9,[307 74 360 27],[]);
makeLink(playing,moving,ready,'[event_code == uint8(2) && alignment_ok]',3,9,[690 74 345 27],[]);
makeLink(playing,ready,moving,'[event_code == uint8(1) && column_allowed && homed && ~already_aligned]',7,5,[330 321 640 44],[675 328]);
makeLink(playing,ready,drop,'[event_code == uint8(3) && drop_allowed && homed]',6,12,[778 357 420 27],[]);
makeLink(playing,drop,ready,'[event_code == uint8(6) && ~puzzle_completed]',10,8,[420 409 380 27],[730 385]);
% If 9th close is counted, the top-level PLAYING -> VALIDATION transition
% occurs on that same semantic event (handled by supervisor/FSM in C).

% ---- DROP_CYCLE: opened feedback + 5s hold + closed feedback/count ----
d1=makeState(drop,'DROP_OPENING',[70 125 270 155],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    drop_gate_open_cmd = true;']));
d2=makeState(drop,'DROP_HOLDING',[478 125 270 155], ...
    'en: drop_gate_open_cmd = true;');
d3=makeState(drop,'DROP_CLOSING',[885 125 270 155], ...
    'en: drop_gate_open_cmd = false;');
defaults{3}=makeDefault(drop,d1,0);
makeLink(drop,d1,d2,'[event_code == uint8(4)]',[3],[9],[350 83 235 27],[]);
makeLink(drop,d2,d3,'[after(5,sec)]',[3],[9],[756 83 235 27],[]);
% Firmware is the one that increments the count AFTER CLOSE_DROP DONE.
% Event code 6 is emitted by the chart adapter only after that increment.

% ===== VALIDATION: FULL/VALIDATING/WIN/CAMERA_ERROR =====
full=makeState(validation,'FULL',[70 115 220 152],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    camera_request = false;']));
validating=makeState(validation,'VALIDATING',[433 115 245 152],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    camera_request = true;\n' ...
 '    buzzer_pattern = uint8(0);\n' ...
 'ex: camera_request = false;']));
win=makeState(validation,'WIN',[842 115 210 152],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    buzzer_pattern = uint8(1);\n' ...
 'du: buzzer_pattern = uint8(0);']));
camError=makeState(validation,'CAMERA_ERROR',[432 456 245 155],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    buzzer_pattern = uint8(0);']));
defaults{4}=makeDefault(validation,full,0);
makeLink(validation,full,validating,'[event_code == uint8(8)]',3,9,[304 75 240 26],[]);
makeLink(validation,validating,win,'[event_code == uint8(9)]',3,9,[702 75 260 26],[]);
makeLink(validation,validating,camError, ...
    '[event_code == uint8(11) || event_code == uint8(12)]', ...
    6,12,[692 335 390 29],[]);
makeLink(validation,validating,camError,'[after(15,sec)]',7,1,[725 381 270 29],[729 414]);
makeLink(validation,camError,validating,'[event_code == uint8(8)]',10,8,[270 356 270 28],[357 334]);
% CAMERA_INVALID (code 10) is NOT silently treated as ERROR:
% the supervisor validates request/session and asserts reset_request,
% causing the parent VALIDATION -> RESET_CYCLE transition.
% Start Over in FULL, WIN, CAMERA_ERROR uses the same validated request.
% Camera ERROR/TIMEOUT is silent and retains all nine counters.

% ===== RESET_CYCLE: time-limited gates, reset happens after CLOSE done =====
r1=makeState(reset,'RESET_OPENING',[70 125 277 170],sprintf([ ...
 'en: motor_stop_cmd = true;\n' ...
 '    camera_request = false;\n' ...
 '    drop_gate_open_cmd = false;\n' ...
 '    reset_gate_open_cmd = true;\n' ...
 '    buzzer_pattern = uint8(2) * uint8(reset_is_loss);']));
r2=makeState(reset,'RESET_HOLDING',[490 125 277 170],sprintf([ ...
 'en: reset_gate_open_cmd = true;\n' ...
 '    buzzer_pattern = uint8(0);']));
r3=makeState(reset,'RESET_CLOSING',[910 125 277 170], ...
    'en: reset_gate_open_cmd = false;');
defaults{5}=makeDefault(reset,r1,0);
makeLink(reset,r1,r2,'[event_code == uint8(14)]',3,9,[360 77 277 30],[]);
makeLink(reset,r2,r3,'[after(3,sec)]',3,9,[782 77 255 30],[]);
% The firmware clears [0,0,0] and selected column at event 16 (CLOSED),
% then goes to IDLE if homed, otherwise HOMING.

% ===== Structural checks BEFORE writing the model =======================
expected={'HOMING','PLAYING','VALIDATION','RESET_CYCLE','FAULT', ...
    'IDLE','MOVING','READY','DROP_CYCLE','DROP_OPENING','DROP_HOLDING', ...
    'DROP_CLOSING','FULL','VALIDATING','WIN','CAMERA_ERROR', ...
    'RESET_OPENING','RESET_HOLDING','RESET_CLOSING'};
found=chart.find('-isa','Stateflow.State');
names=cell(1,numel(found));
for k=1:numel(found),names{k}=char(found(k).Name);end
assert(numel(found)==numel(expected),'Unexpected Stateflow state count');
for k=1:numel(expected)
    assert(any(strcmp(names,expected{k})),['Missing state ' expected{k}]);
end
for k=1:numel(defaults)
    assert(isempty(defaults{k}.Source),'Default arrow must have no source');
    assert(isempty(char(defaults{k}.LabelString)), ...
        'Default arrow must be unconditionally labeled');
end
allData=chart.find('-isa','Stateflow.Data');
for k=1:numel(allData)
    sz=char(allData(k).Props.Array.Size);
    assert(strcmp(sz,'1') || strcmp(sz,'[1]'), ...
        ['Non-scalar data ' char(allData(k).Name)]);
end
save_system(model,path);
fprintf('Saved V5: %s\n',path);
fprintf('Verified %d states; %d scalar signals; %d unconditional defaults.\n', ...
    numel(found),numel(allData),numel(defaults));
fprintf('MATLAB model update and behavior simulation are NOT yet validated.\n');
open_system([model '/GameSupervisor']);
end

% ---- Same Stateflow API primitives as the MATLAB-validated V4 builder ----
function d=addData(parent,name,scope,dtype,initial)
d=Stateflow.Data(parent);
d.Name=name;
d.Scope=scope;
d.Props.Type.Method='Built-in';
d.DataType=dtype;
d.Props.Array.Size='1';
if ~strcmp(scope,'Input'),d.Props.InitialValue=initial;end
end
function s=makeState(parent,name,rect,actions)
s=Stateflow.State(parent);
s.Position=rect;
s.FontSize=12;
if isempty(actions)
    s.Name=name;
else
    actions=strrep(actions,'\n',sprintf('\n'));
    s.LabelString=sprintf('%s\n%s',name,actions);
end
end
function noPreview(s)
try,s.ContentPreviewEnabled=false;catch,end
end
function t=makeDefault(parent,dst,clockPos)
t=Stateflow.Transition(parent);
t.Destination=dst;
t.DestinationOClock=clockPos;
if clockPos==9,delta=[-42 0];
elseif clockPos==3,delta=[42 0];
elseif clockPos==6,delta=[0 42];
else,delta=[0 -42];end
t.SourceEndpoint=t.DestinationEndpoint+delta;
t.MidPoint=t.DestinationEndpoint+delta/2;
end
function t=makeLink(parent,src,dst,label,srcClock,dstClock,labelRect,midPt)
t=Stateflow.Transition(parent);
t.Source=src;
t.Destination=dst;
t.LabelString=label;
t.SourceOClock=srcClock;
t.DestinationOClock=dstClock;
t.FontSize=11;
if ~isempty(midPt),t.MidPoint=midPt;end
if ~isempty(labelRect),t.LabelPosition=labelRect;end
end
