GAME_EDITOR_UPDATE_OWN = 1;
GAME_EDITOR_UPDATE_OTHER = 2;
GAME_EDITOR_UPDATE_QUERY = 3;

local RESYNC_DELAY = 1.5;

function GameEditor_FillRow(target, source)
	for column in pairs(target) do
		if ( source[column] == nil ) then
			target[column] = nil;
		end
	end

	for column, value in pairs(source) do
		target[column] = value;
	end
end

function GameEditor_MergeRow(base, mine, theirs, same)
	local taken, conflicts = {}, {};

	for column, value in pairs(theirs) do
		local own = mine[column];

		if ( own == nil or same(own, base[column]) ) then
			if ( not same(own, value) ) then
				table.insert(taken, column);
			end

			mine[column] = value;
		elseif ( not same(own, value) and not same(value, base[column]) ) then
			table.insert(conflicts, column);
		end
	end

	return taken, conflicts;
end

function GameEditor_FieldLabel(tableName, column)
	local fields = GameEditorData and GameEditorData.Fields and GameEditorData.Fields[tableName];
	local label = fields and fields[column] and fields[column].label;
	return label and label ~= "" and label or column;
end

function GameEditor_ValueText(value)
	local text = tostring(value == nil and "" or value);
	text = string.gsub(string.gsub(text, "[\r\n]+", " "), "|", "||");

	if ( string.len(text) > 42 ) then
		text = string.gsub(string.sub(text, 1, 40), "[\192-\255][\128-\191]*$", "").."...";
	end

	return text ~= "" and text or "(empty)";
end

function GameEditor_ConflictLines(tableName, doc, limit)
	local columns = {};

	for column in pairs(doc.conflicts or {}) do
		table.insert(columns, column);
	end

	table.sort(columns);
	local lines = {};

	for index, column in ipairs(columns) do
		if ( index > (limit or 8) ) then
			table.insert(lines, format("and %d more", #columns - index + 1));
			break;
		end

		table.insert(lines, format("%s: yours %s, theirs %s", GameEditor_FieldLabel(tableName, column), GameEditor_ValueText(doc.values[column]), GameEditor_ValueText(doc.original[column])));
	end

	return lines;
end

function GameEditor_TakeTheirs(doc)
	local taken = {};

	for column in pairs(doc.conflicts or {}) do
		doc.values[column] = doc.original[column];
		table.insert(taken, column);
	end

	doc.conflicts = nil;
	doc.remoteChanged = false;
	return taken;
end

function GameEditor_RebaseDoc(doc, theirs, own, editor, same)
	local taken, conflicts = GameEditor_MergeRow(own and doc.saving or doc.original, doc.values, theirs, same);
	GameEditor_FillRow(doc.original, theirs);
	local open = own and {} or doc.conflicts or {};

	for _, column in ipairs(conflicts) do
		open[column] = true;
	end

	for column in pairs(open) do
		if ( same(doc.values[column], doc.original[column]) ) then
			open[column] = nil;
		end
	end

	doc.conflicts = open;
	doc.remoteChanged = next(open) ~= nil;

	if ( not own and editor and editor ~= "" ) then
		doc.remoteBy = editor;
	end

	return taken, conflicts;
end

function GameEditor_RemoteName(doc)
	return doc.remoteBy and doc.remoteBy ~= "" and doc.remoteBy or "Someone else";
end

function GameEditor_QueryDbcRow(tableName, id)
	if ( not DbcEditor_Query ) then
		return false;
	end

	local ok, sent = pcall(DbcEditor_Query, tableName, id);
	return ok and (sent == true or sent == 1);
end

local synced = false;
local resyncIn;
local frame = CreateFrame("Frame", "GameEditorDbcSyncEvents");
frame:Hide();
frame:RegisterEvent("GAME_EDITOR_MODE_CHANGED");
frame:RegisterEvent("DBC_TABLE_RELOADED");
frame:SetScript("OnEvent", function(self, event, value)
	if ( event == "DBC_TABLE_RELOADED" ) then
		GameEditor_InvalidateDbcList(value);

		if ( synced ) then
			resyncIn = RESYNC_DELAY;
			self:Show();
		end
	elseif ( not synced and (value == 1 or value == true) ) then
		synced = GameEditor_QueryDbcRow("", 0);
	end
end);
frame:SetScript("OnUpdate", function(self, elapsed)
	resyncIn = resyncIn - elapsed;

	if ( resyncIn <= 0 ) then
		self:Hide();
		GameEditor_QueryDbcRow("", 0);
	end
end);
