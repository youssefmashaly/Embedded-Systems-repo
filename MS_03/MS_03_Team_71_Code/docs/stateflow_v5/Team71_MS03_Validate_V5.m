function Team71_MS03_Validate_V5()
% Run AFTER Team71_MS03_Build_V5.
% Makes a copy of the native SLX before checking it. Does not rename model.
model='MS_03_Team_71_Diagram_V5';
folder=fileparts(mfilename('fullpath'));
if isempty(folder),folder=pwd;end
path=fullfile(folder,[model '.slx']);
backup=fullfile(folder,[model '_BACKUP.slx']);
assert(isfile(path),'Cannot find V5 .slx beside this script; run builder first.');
if ~isfile(backup)
    copyfile(path,backup);
    fprintf('Backup saved to %s\n',backup);
end
load_system(path);
assert(bdIsLoaded(model),'V5 model not loaded.');
rt=sfroot;
ch=rt.find('-isa','Stateflow.Chart','Path',[model '/GameSupervisor']);
assert(numel(ch)==1,'Expected exactly one Stateflow chart.');
ch=ch(1);
stateNames={ 'HOMING','IDLE','MOVING','READY','DROP_OPENING', ...
    'DROP_HOLDING','DROP_CLOSING','FULL','VALIDATING','WIN', ...
    'CAMERA_ERROR','RESET_OPENING','RESET_HOLDING','RESET_CLOSING', ...
    'FAULT','PLAYING','VALIDATION','DROP_CYCLE','RESET_CYCLE' };
states=ch.find('-isa','Stateflow.State');
assert(numel(states)==numel(stateNames),'Unexpected state count.');
found=cell(1,numel(states));
for k=1:numel(states),found{k}=char(states(k).Name);end
for k=1:numel(stateNames)
    assert(any(strcmp(found,stateNames{k})),['Missing ' stateNames{k}]);
end
% Check that all default arrows have no guard/event label.
trans=ch.find('-isa','Stateflow.Transition');
numDefaults=0;
for k=1:numel(trans)
    if isempty(trans(k).Source)
        numDefaults=numDefaults+1;
        assert(isempty(strtrim(char(trans(k).LabelString))), ...
            'A default transition unexpectedly has a condition.');
    end
end
assert(numDefaults==5,'Expected five unconditional default arrows.');
fprintf('Structural check passed: %d states, %d transitions, %d defaults.\n', ...
    numel(states),numel(trans),numDefaults);
try
    set_param(model,'SimulationCommand','update');
    fprintf('PASS: Simulink model update accepted V5.\n');
catch ME
    fprintf(2,'Model update FAILED; original and backup were preserved.\n%s\n',ME.message);
    rethrow(ME);
end
save_system(model);
fprintf('Saved validated model: %s\n',path);
fprintf('NOTE: Simulink update alone does NOT prove full scenario simulation,\n');
fprintf('      physical hardware safety, or correspondence to future code changes.\n');
end
