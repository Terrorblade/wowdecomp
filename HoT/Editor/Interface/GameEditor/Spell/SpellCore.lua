-- Spell editor core: data access, the open spell documents, events and ref resolvers.

GameEditorSpell = GameEditorSpell or {};

local SE = GameEditorSpell;
local Data = GameEditorData or {};

SE.TABLE = "Spell";
SE.LOCALE_MASK = 16712190;
SE.MAX_RECENT = 40;

SE.SCHOOL_COLORS = {
	[0] = { 1, 1, 0.55 },
	[1] = { 1, 0.9, 0.5 },
	[2] = { 1, 0.5, 0 },
	[3] = { 0.3, 1, 0.3 },
	[4] = { 0.5, 1, 1 },
	[5] = { 0.6, 0.6, 1 },
	[6] = { 1, 0.5, 1 },
};

SE.SCHOOL_NAMES = { [0] = "Physical", "Holy", "Fire", "Nature", "Frost", "Shadow", "Arcane" };

SE.VISUAL_KIT_COLUMNS = {
	"m_precastKit", "m_castKit", "m_impactKit", "m_stateKit", "m_stateDoneKit", "m_channelKit", "m_casterImpactKit", "m_targetImpactKit",
	"m_missileTargetingKit", "m_instantAreaKit", "m_impactAreaKit", "m_persistentAreaKit",
};

SE.recent = SE.recent or {};
SE.stamp = 0;
SE.grids = {};
SE.editors = {};
SE.listeners = {};
SE.pendingSave = {};
SE.reservedIds = {};

-- Small helpers ------------------------------------------------------------------------------------------

function SE.Copy(source)
	local copy = {};

	for key, value in pairs(source or {}) do
		copy[key] = value;
	end

	return copy;
end

function SE.SameValue(a, b)
	if ( a == nil and b == nil ) then
		return true;
	end

	if ( type(a) == "number" or type(b) == "number" ) then
		return tonumber(a) == tonumber(b);
	end

	return tostring(a or "") == tostring(b or "");
end

function SE.IsOk(value)
	return value == 1 or value == true;
end

function SE.Number(value)
	return tonumber(value) or 0;
end

function SE.Lower(text)
	return string.lower(tostring(text or ""));
end

function SE.Trim(value)
	local text = format("%.2f", tonumber(value) or 0);
	text = string.gsub(text, "(%..-)0+$", "%1");
	text = string.gsub(text, "%.$", "");
	return text;
end

function SE.Color(color)
	return format("|cff%02x%02x%02x", floor(color[1] * 255), floor(color[2] * 255), floor(color[3] * 255));
end

-- "123 sec", "1.5 min", "2 hrs" from milliseconds.
function SE.FormatTime(ms)
	ms = tonumber(ms) or 0;
	local seconds = ms / 1000;

	if ( seconds < 60 ) then
		return SE.Trim(seconds).." sec";
	elseif ( seconds < 3600 ) then
		return SE.Trim(seconds / 60).." min";
	elseif ( seconds < 86400 ) then
		return SE.Trim(seconds / 3600).." hrs";
	end

	return SE.Trim(seconds / 86400).." days";
end

-- Unit GUIDs come as 0x hex strings, the editor C++ parses decimal.
function SE.GuidToDecimal(guid)
	if ( not guid or guid == "" ) then
		return nil;
	end

	if ( string.find(guid, "^%d+$") ) then
		return guid;
	end

	local hex = string.gsub(guid, "^0[xX]", "");
	local digits = { 0 };

	for index = 1, #hex do
		local carry = tonumber(string.sub(hex, index, index), 16);

		if ( not carry ) then
			return nil;
		end

		for position = 1, #digits do
			local value = digits[position] * 16 + carry;
			digits[position] = mod(value, 10);
			carry = floor(value / 10);
		end

		while ( carry > 0 ) do
			table.insert(digits, mod(carry, 10));
			carry = floor(carry / 10);
		end
	end

	local parts = {};

	for position = #digits, 1, -1 do
		table.insert(parts, digits[position]);
	end

	local text = string.gsub(table.concat(parts), "^0+", "");
	return text ~= "" and text or "0";
end

-- DBC access --------------------------------------------------------------------------------------------

local schemas = {};

local function NormalizeType(kind)
	if ( kind == 0 or kind == "uint" or kind == "uint32" ) then
		return "uint";
	elseif ( kind == 1 or kind == 4 or kind == 5 or kind == "int" or kind == "int32" or kind == "bool" ) then
		return "int";
	elseif ( kind == 2 or kind == "float" ) then
		return "float";
	elseif ( kind == 3 or kind == "string" ) then
		return "string";
	end

	return "int";
end

SE.NormalizeType = NormalizeType;

-- Column order and types of a DBC, from the C++ binding when it is there, otherwise from the generated data.
function SE.Schema(tableName)
	local schema = schemas[tableName];

	if ( schema ) then
		return schema;
	end

	schema = { columns = {}, types = {}, index = {}, dropped = {} };

	local source;

	if ( DbcEditor_GetSchema ) then
		local ok, result = pcall(DbcEditor_GetSchema, tableName);

		if ( ok and type(result) == "table" and #result > 0 ) then
			source = result;
		end
	end

	if ( source ) then
		for index, column in ipairs(source) do
			local name = column.name or column[1];
			table.insert(schema.columns, name);
			schema.types[name] = NormalizeType(column.type or column[2]);
			schema.index[name] = index;
			schema.dropped[name] = column.stored == false or nil;
		end
	else
		local fields = Data.Fields and Data.Fields[tableName] or {};

		for index, name in ipairs(Data.Columns and Data.Columns[tableName] or {}) do
			table.insert(schema.columns, name);
			schema.types[name] = NormalizeType(fields[name] and fields[name].type or "int");
			schema.index[name] = index;
		end
	end

	if ( #schema.columns > 0 ) then
		schemas[tableName] = schema;
	end

	return schema;
end

-- Row as column -> value, accepts both the map and the 1-based array shape from the C++ side.
function SE.GetRow(tableName, id)
	id = tonumber(id);

	if ( not DbcEditor_GetRow or not id ) then
		return nil;
	end

	local ok, row = pcall(DbcEditor_GetRow, tableName, id);

	if ( not ok or type(row) ~= "table" ) then
		return nil;
	end

	if ( row[1] ~= nil and row.m_id == nil and row.id == nil ) then
		local map = {};
		local schema = SE.Schema(tableName);

		for index, value in ipairs(row) do
			local name = schema.columns[index];

			if ( name ) then
				map[name] = value;
			end
		end

		return map;
	end

	return row;
end

function SE.RowExists(tableName, id)
	return SE.GetRow(tableName, id) ~= nil;
end

function SE.Find(tableName, text, limit)
	if ( not DbcEditor_Find ) then
		return {};
	end

	local ok, result = pcall(DbcEditor_Find, tableName, text or "", limit or 200);

	if ( not ok or type(result) ~= "table" ) then
		return {};
	end

	local items = {};

	for _, row in ipairs(result) do
		local id = tonumber(row.id or row[1]);

		if ( id ) then
			table.insert(items, { id = id, name = row.name or row.text or row[2] or "" });
		end
	end

	return items;
end

-- Rows whose name holds text and that pass every where entry { columns = { ... }, value = v }, one column matching is enough.
function SE.Filter(tableName, text, where, limit)
	if ( not DbcEditor_Filter ) then
		return {};
	end

	local ok, result = pcall(DbcEditor_Filter, tableName, { text = text or "", where = where or {} }, limit);

	if ( not ok or type(result) ~= "table" ) then
		return {};
	end

	return result;
end

function SE.MaxId(tableName)
	local maxId = 0;

	if ( DbcEditor_GetMaxId ) then
		local ok, value = pcall(DbcEditor_GetMaxId, tableName);

		if ( ok ) then
			maxId = tonumber(value) or 0;
		end
	end

	return max(maxId, SE.reservedIds[tableName] or 0);
end

function SE.NextId(tableName)
	local id = SE.MaxId(tableName) + 1;
	SE.reservedIds[tableName] = id;
	return id;
end

-- A full row in schema order, missing columns become 0 or "", integers are rounded.
function SE.FullRow(tableName, values)
	local schema = SE.Schema(tableName);
	local row = {};

	for _, name in ipairs(schema.columns) do
		local kind = schema.types[name];
		local value = values[name];

		if ( kind == "string" ) then
			row[name] = value ~= nil and tostring(value) or "";
		elseif ( kind == "float" ) then
			row[name] = tonumber(value) or 0;
		else
			row[name] = floor((tonumber(value) or 0) + 0.5);
		end
	end

	return row;
end

function SE.EmptyRow(tableName, id)
	local row = SE.FullRow(tableName, {});
	row.m_id = id;
	return row;
end

function SE.DiffCount(values, original, columns)
	local count = 0;

	for _, column in ipairs(columns) do
		if ( not SE.SameValue(values[column], original[column]) ) then
			count = count + 1;
		end
	end

	return count;
end

function SE.VisibleCount(tableName, columns)
	local dropped = SE.Schema(tableName).dropped;
	local count = 0;

	for _, column in ipairs(columns) do
		if ( not dropped[column] ) then
			count = count + 1;
		end
	end

	return count;
end

function SE.SaveRow(tableName, doc, row)
	local base = false;

	if ( not doc.isNew ) then
		base = SE.FullRow(tableName, doc.original);
		base.m_id = doc.id;
	end

	return pcall(DbcEditor_Save, tableName, doc.id, row, base);
end

function SE.AskConflict(tableName, doc, saveMine, useTheirs)
	local lines = GameEditor_ConflictLines(tableName, doc);
	NoggitFeedback_EndRetry(tableName, doc.id, format("%s %d was changed by someone else, choose which changes to keep", tableName, doc.id));
	NoggitMessageBox_Show("Changed by someone else", format("%s also changed %s %d.\n\n%s", GameEditor_RemoteName(doc), tableName, doc.id, table.concat(lines, "\n")), {
		{ text = "Save mine", onClick = saveMine },
		{ text = "Use theirs", onClick = function() useTheirs(GameEditor_TakeTheirs(doc)); end },
		{ text = "Cancel" },
	});
end

-- Readable lookups for the small spell DBCs ------------------------------------------------------------

function SE.CastTimeInfo(id)
	local row = SE.GetRow("SpellCastTimes", id);

	if ( not row ) then
		return nil, nil;
	end

	local ms = SE.Number(row.m_base);
	local text = ms <= 0 and "Instant" or (SE.Trim(ms / 1000).." sec cast");
	local perLevel = SE.Number(row.m_perLevel);

	if ( perLevel ~= 0 ) then
		text = text..format(", %s ms per level, min %s", SE.Trim(perLevel), SE.Trim(SE.Number(row.m_minimum)));
	end

	return ms, text;
end

function SE.DurationInfo(id)
	local row = SE.GetRow("SpellDuration", id);

	if ( not row ) then
		return nil, nil;
	end

	local ms = SE.Number(row.m_duration);

	if ( ms < 0 ) then
		return -1, "Until cancelled";
	end

	local text = SE.FormatTime(ms);
	local maxMs = SE.Number(row.m_maxDuration);

	if ( SE.Number(row.m_durationPerLevel) ~= 0 or (maxMs > 0 and maxMs ~= ms) ) then
		text = text..format(" (+%s ms per level, max %s)", SE.Trim(SE.Number(row.m_durationPerLevel)), SE.FormatTime(maxMs));
	end

	return ms, text;
end

function SE.RangeInfo(id)
	local row = SE.GetRow("SpellRange", id);

	if ( not row ) then
		return nil;
	end

	local minHostile = SE.Number(row["m_rangeMin[0]"]);
	local maxHostile = SE.Number(row["m_rangeMax[0]"]);
	local minFriend = SE.Number(row["m_rangeMin[1]"]);
	local maxFriend = SE.Number(row["m_rangeMax[1]"]);
	local name = row["m_displayName[0]"] or row.Name or "";
	local yards;

	if ( minHostile > 0 ) then
		yards = format("%s-%s yd", SE.Trim(minHostile), SE.Trim(maxHostile));
	else
		yards = format("%s yd", SE.Trim(maxHostile));
	end

	if ( maxFriend ~= maxHostile or minFriend ~= minHostile ) then
		yards = yards..format(", friendly %s yd", SE.Trim(maxFriend));
	end

	local text = name ~= "" and (name.." - "..yards) or yards;
	return { min = minHostile, max = maxHostile, name = name, text = text, yards = yards };
end

function SE.RadiusInfo(id)
	local row = SE.GetRow("SpellRadius", id);

	if ( not row ) then
		return nil, nil;
	end

	local radius = SE.Number(row.m_radius);
	local text = SE.Trim(radius).." yd";

	if ( SE.Number(row.m_radiusPerLevel) ~= 0 ) then
		text = text..format(" (+%s per level, max %s)", SE.Trim(SE.Number(row.m_radiusPerLevel)), SE.Trim(SE.Number(row.m_radiusMax)));
	end

	return radius, text;
end

function SE.IconPath(iconId)
	local row = SE.GetRow("SpellIcon", iconId);
	local path = row and (row.m_textureFilename or row.name);

	if ( path and path ~= "" ) then
		return path;
	end

	return "Interface\\Icons\\INV_Misc_QuestionMark";
end

function SE.IconShortName(path)
	local _, _, short = string.find(path or "", "([^\\/]+)$");
	return short or path or "";
end

-- Icon of a spell row, or of a spell id when only the id is known.
function SE.SpellIcon(spellId, values)
	if ( values ) then
		return SE.IconPath(values.m_spellIconID);
	end

	local _, _, icon = GetSpellInfo(spellId);

	if ( icon ) then
		return icon;
	end

	local row = SE.GetRow(SE.TABLE, spellId);
	return SE.IconPath(row and row.m_spellIconID or 0);
end

function SE.SpellName(spellId)
	local name, rank = GetSpellInfo(spellId);

	if ( not name ) then
		local row = SE.GetRow(SE.TABLE, spellId);

		if ( row ) then
			name, rank = row["m_name[0]"], row["m_nameSubtext[0]"];
		end
	end

	return name, rank;
end

function SE.SchoolText(mask)
	mask = SE.Number(mask);
	local names = {};

	for bit = 0, 6 do
		if ( GameEditor_HasBit(mask, bit) ) then
			table.insert(names, SE.Color(SE.SCHOOL_COLORS[bit])..SE.SCHOOL_NAMES[bit].."|r");
		end
	end

	return #names > 0 and table.concat(names, ", ") or "No school";
end

function SE.EnumText(enumName, value)
	local enum = Data.Enums and Data.Enums[enumName];
	local name = enum and enum[tonumber(value) or value];
	return name and tostring(name) or tostring(value or 0);
end

-- Ref resolvers and searchers for the grids ----------------------------------------------------------

local listCache = {};

local function ListAll(tableName, describe)
	if ( listCache[tableName] ) then
		return listCache[tableName];
	end

	local items = {};

	for _, item in ipairs(GameEditor_DbcList(tableName)) do
		local row = SE.GetRow(tableName, item.value);

		if ( row ) then
			table.insert(items, { value = item.value, text = describe(row, item.value) or "" });
		end
	end

	listCache[tableName] = items;
	return items;
end

local function RegisterList(ref, tableName, describe)
	GameEditor_RefLists[ref] = function()
		return ListAll(tableName, describe);
	end;
end

function SE.InvalidateLists(tableName)
	if ( tableName ) then
		listCache[tableName] = nil;
	else
		listCache = {};
	end
end

local MISSING = "|cffff6060no such row|r";

function SE.RegisterResolvers()
	local resolvers = GameEditor_RefResolvers;

	resolvers["dbc:SpellCastTimes"] = function(value)
		local _, text = SE.CastTimeInfo(value);
		return text or MISSING;
	end;

	resolvers["dbc:SpellDuration"] = function(value)
		local _, text = SE.DurationInfo(value);
		return text or MISSING;
	end;

	resolvers["dbc:SpellRange"] = function(value)
		local info = SE.RangeInfo(value);
		return info and info.text or MISSING;
	end;

	resolvers["dbc:SpellRadius"] = function(value)
		local _, text = SE.RadiusInfo(value);
		return text or MISSING;
	end;

	resolvers["dbc:SpellIcon"] = function(value)
		local row = SE.GetRow("SpellIcon", value);
		return row and SE.IconShortName(row.m_textureFilename) or MISSING;
	end;

	resolvers["dbc:SpellVisual"] = function(value)
		local row = SE.GetRow("SpellVisual", value);

		if ( not row ) then
			return MISSING;
		end

		local kits = 0;

		for _, column in ipairs(SE.VISUAL_KIT_COLUMNS) do
			if ( SE.Number(row[column]) ~= 0 ) then
				kits = kits + 1;
			end
		end

		return format("%d kit%s%s", kits, kits == 1 and "" or "s", SE.Number(row.m_missileModel) ~= 0 and ", missile" or "");
	end;

	resolvers["dbc:SpellMissile"] = function(value)
		local row = SE.GetRow("SpellMissile", value);

		if ( not row ) then
			return MISSING;
		end

		return format("gravity %s, speed %s-%s", SE.Trim(SE.Number(row.m_gravity)), SE.Trim(SE.Number(row.m_defaultSpeedMin)), SE.Trim(SE.Number(row.m_defaultSpeedMax)));
	end;

	resolvers["dbc:SpellDescriptionVariables"] = function(value)
		local row = SE.GetRow("SpellDescriptionVariables", value);

		if ( not row ) then
			return MISSING;
		end

		local formula = string.gsub(tostring(row.m_variables or ""), "[\r\n]+", "  ");
		return string.sub(formula, 1, 80);
	end;

	RegisterList("dbc:SpellCastTimes", "SpellCastTimes", function(_, id)
		local _, text = SE.CastTimeInfo(id);
		return text;
	end);

	RegisterList("dbc:SpellDuration", "SpellDuration", function(_, id)
		local _, text = SE.DurationInfo(id);
		return text;
	end);

	RegisterList("dbc:SpellRange", "SpellRange", function(_, id)
		local info = SE.RangeInfo(id);
		return info and info.text;
	end);

	RegisterList("dbc:SpellRadius", "SpellRadius", function(_, id)
		local _, text = SE.RadiusInfo(id);
		return text;
	end);

	RegisterList("dbc:SpellIcon", "SpellIcon", function(row)
		return SE.IconShortName(row.m_textureFilename);
	end);
end

-- Events --------------------------------------------------------------------------------------------------

function SE.On(event, handler)
	SE.listeners[event] = SE.listeners[event] or {};
	table.insert(SE.listeners[event], handler);
end

function SE.Fire(event, ...)
	for _, handler in ipairs(SE.listeners[event] or {}) do
		local ok, err = pcall(handler, ...);

		if ( not ok ) then
			GameEditor_Print("Spell editor: "..event.." handler failed: "..tostring(err), 1, 0.3, 0.3);
		end
	end
end

local GAME_EVENTS = {
	"DBC_EDITOR_RESULT", "DBC_RECORD_UPDATED", "DBC_EDITOR_ROW", "DBC_TABLE_RELOADED",
	"WORLD_SCRIPT_NAMES",
	"GAME_EDITOR_SELECTION_CHANGED", "PLAYER_TARGET_CHANGED",
};

function SE.InitEvents()
	if ( SE.eventFrame ) then
		return;
	end

	local frame = CreateFrame("Frame", "GameEditorSpellEvents", EditorParent);

	for _, event in ipairs(GAME_EVENTS) do
		frame:RegisterEvent(event);
	end

	frame:SetScript("OnEvent", function(_, event, ...)
		if ( event == "DBC_RECORD_UPDATED" or event == "DBC_TABLE_RELOADED" ) then
			local tableName = ...;
			SE.InvalidateLists(tableName);
		end

		SE.Fire(event, ...);
		SE.CloseSavedAway();
	end);

	SE.eventFrame = frame;
end

-- Open spell documents -------------------------------------------------------------------------------

-- Every open spell is a document { id, values, original, exists, isNew, appliedLocal, conflicts, remoteChanged, remoteBy, world }, SE.cur is the active one.
SE.docs = SE.docs or {};
SE.MAX_DOCS = 30;

local useCounter = 0;

function SE.Current()
	return SE.cur;
end

function SE.CurrentId()
	return SE.cur and SE.cur.id;
end

function SE.GetValue(column)
	return SE.cur and SE.cur.values[column];
end

function SE.Docs()
	return SE.docs;
end

function SE.FindDoc(id)
	id = tonumber(id);

	for index, doc in ipairs(SE.docs) do
		if ( doc.id == id ) then
			return doc, index;
		end
	end
end

function SE.DocIndex(doc)
	for index, existing in ipairs(SE.docs) do
		if ( existing == doc ) then
			return index;
		end
	end
end

function SE.RegisterGrid(grid)
	grid.seStamp = -1;
	table.insert(SE.grids, grid);
	SE.SyncGrid(grid);
	return grid;
end

-- Spell grids share the values and original tables of the open spell, they only need a refresh.
function SE.SyncGrid(grid, force)
	local cur = SE.cur;

	if ( not cur ) then
		return;
	end

	if ( grid.values ~= cur.values or grid.original ~= cur.original ) then
		grid.values = cur.values;
		grid.original = cur.original;
		force = true;
	end

	if ( force or grid.seStamp ~= SE.stamp ) then
		grid.seStamp = SE.stamp;
		grid:Refresh();
	end
end

function SE.RefreshVisibleGrids(source)
	for _, grid in ipairs(SE.grids) do
		if ( grid ~= source and grid.frame:IsVisible() ) then
			SE.SyncGrid(grid);
		end
	end
end

-- Called after any value of the open spell changed, source is the grid or widget that changed it.
function SE.Changed(column, source)
	SE.stamp = SE.stamp + 1;

	if ( source and source.seStamp ) then
		source.seStamp = SE.stamp;
	end

	SE.RefreshVisibleGrids(source);
	SE.Fire("VALUE_CHANGED", column, source);
	SE.QueueRefresh();
end

function SE.SetValue(column, value, source)
	if ( not SE.cur ) then
		return;
	end

	if ( SE.SameValue(SE.cur.values[column], value) and type(SE.cur.values[column]) == type(value) ) then
		return;
	end

	SE.cur.values[column] = value;
	SE.Changed(column, source);
end

function SE.QueueRefresh()
	SE.refreshQueued = true;
end

-- Runs once per frame from the main panel, keeps the header, sidebar and previews cheap while typing.
function SE.FlushRefresh()
	if ( SE.refreshQueued ) then
		SE.refreshQueued = false;
		SE.Fire("REFRESH");
	end
end

function SE.DocChangeCount(doc, columns)
	if ( not doc ) then
		return 0;
	end

	return SE.DiffCount(doc.values, doc.original, columns or SE.Schema(SE.TABLE).columns);
end

function SE.ChangeCount(columns)
	return SE.DocChangeCount(SE.cur, columns);
end

function SE.DocIsDirty(doc)
	return doc ~= nil and (doc.isNew or SE.DocChangeCount(doc) > 0);
end

function SE.IsDirty()
	return SE.DocIsDirty(SE.cur);
end

-- Spell row changes or unsaved server rows of a document.
function SE.DocHasUnsaved(doc)
	return SE.DocIsDirty(doc) or (SE.DocWorldDirty ~= nil and SE.DocWorldDirty(doc));
end

function SE.ChangedColumns()
	local list = {};
	local cur = SE.cur;

	if ( cur ) then
		for _, column in ipairs(SE.Schema(SE.TABLE).columns) do
			if ( not SE.SameValue(cur.values[column], cur.original[column]) ) then
				table.insert(list, column);
			end
		end
	end

	return list;
end

function SE.AddRecent(id)
	for index, existing in ipairs(SE.recent) do
		if ( existing == id ) then
			table.remove(SE.recent, index);
			break;
		end
	end

	table.insert(SE.recent, 1, id);

	while ( #SE.recent > SE.MAX_RECENT ) do
		table.remove(SE.recent);
	end

	SE.Fire("RECENT_CHANGED");
end

function SE.RemoveRecent(id)
	for index, existing in ipairs(SE.recent) do
		if ( existing == id ) then
			table.remove(SE.recent, index);
			break;
		end
	end

	SE.Fire("RECENT_CHANGED");
end

-- Commits a focused line edit into the spell it belongs to before the active spell changes.
local function ClearEditFocus()
	local focus = GetCurrentKeyBoardFocus and GetCurrentKeyBoardFocus();

	if ( focus and focus.ClearFocus ) then
		focus:ClearFocus();
	end
end

local function SetCurrent(doc)
	if ( doc ) then
		useCounter = useCounter + 1;
		doc.usedAt = useCounter;
	end

	SE.cur = doc;
	SE.stamp = SE.stamp + 1;
	SE.RefreshVisibleGrids();
	SE.Fire("SPELL_LOADED", doc);
	SE.QueueRefresh();
end

-- Swaps the values of a document, the active one reloads every view.
local function ReplaceValues(doc, values, original)
	doc.values = values;
	doc.original = original;

	if ( doc == SE.cur ) then
		SetCurrent(doc);
	else
		SE.stamp = SE.stamp + 1;
		SE.QueueRefresh();
	end
end

function SE.Activate(doc)
	if ( doc == SE.cur or (doc and not SE.DocIndex(doc)) ) then
		return;
	end

	ClearEditFocus();
	SetCurrent(doc);
end

-- Next or previous tab, wraps around.
function SE.CycleDoc(step)
	local count = #SE.docs;

	if ( count < 2 ) then
		GameEditor_Notify("There is no other spell tab to switch to.", "info");
		return;
	end

	local index = SE.DocIndex(SE.cur) or 1;
	index = mod(index - 1 + (step or 1) + count, count) + 1;
	SE.Activate(SE.docs[index]);
end

-- Undoes ApplyLocal on the client, the C++ keeps the row from before the first apply.
function SE.RevertLocalRow(tableName, id, original)
	if ( DbcEditor_RevertLocal ) then
		local ok, reverted = pcall(DbcEditor_RevertLocal, tableName, id);

		if ( ok ) then
			return reverted;
		end
	end

	if ( original and DbcEditor_ApplyLocal ) then
		pcall(DbcEditor_ApplyLocal, tableName, id, SE.FullRow(tableName, original));
	end
end

function SE.DiscardSpellLocal(doc)
	doc = doc or SE.cur;

	if ( doc and doc.appliedLocal ) then
		SE.RevertLocalRow(SE.TABLE, doc.id, doc.exists and doc.original);
	end

	if ( doc ) then
		doc.appliedLocal = false;
	end
end

local function RemoveDoc(doc)
	local index = SE.DocIndex(doc);

	if ( not index ) then
		return;
	end

	if ( doc == SE.cur ) then
		ClearEditFocus();
	end

	SE.DiscardSpellLocal(doc);
	doc.closeAfterSave = nil;
	table.remove(SE.docs, index);

	if ( doc == SE.cur ) then
		SetCurrent(SE.docs[index] or SE.docs[index - 1]);
	else
		SE.QueueRefresh();
	end
end

function SE.KeepDocsOpen()
	for _, doc in ipairs(SE.docs) do
		doc.closeAfterSave = nil;
	end
end

function SE.CloseSavedAway()
	for index = #SE.docs, 1, -1 do
		local doc = SE.docs[index];

		if ( doc and doc.closeAfterSave and not SE.pendingSave[doc.id] and not SE.DocHasUnsaved(doc) ) then
			RemoveDoc(doc);
		end
	end
end

-- Keeps the tab count bounded by closing the longest unused saved tabs.
local function TrimDocs(keep)
	while ( #SE.docs > SE.MAX_DOCS ) do
		local oldest;

		for _, doc in ipairs(SE.docs) do
			if ( doc ~= keep and doc ~= SE.cur and not SE.DocHasUnsaved(doc) and not SE.pendingSave[doc.id]
				and (not oldest or (doc.usedAt or 0) < (oldest.usedAt or 0)) ) then
				oldest = doc;
			end
		end

		if ( not oldest ) then
			return;
		end

		RemoveDoc(oldest);
	end
end

-- New documents open right of the active tab.
local function AddDoc(doc)
	doc.world = doc.world or {};
	local index = SE.DocIndex(SE.cur);
	table.insert(SE.docs, index and (index + 1) or (#SE.docs + 1), doc);
	ClearEditFocus();
	SetCurrent(doc);
	TrimDocs(doc);
end

-- Components with their own unsaved state (visual editors, world tables) register here so saving and closing can ask once.
function SE.RegisterEditor(editor)
	table.insert(SE.editors, editor);
end

function SE.DirtyEditors()
	local list = {};

	for _, editor in ipairs(SE.editors) do
		if ( editor:IsDirty() ) then
			table.insert(list, editor);
		end
	end

	return list;
end

-- True when anything in the spell editor has unsaved changes, in any tab.
function SE.AnyUnsaved()
	for _, doc in ipairs(SE.docs) do
		if ( SE.DocHasUnsaved(doc) ) then
			return true;
		end
	end

	return #SE.DirtyEditors() > 0;
end

function SE.DiscardLocal()
	SE.DiscardSpellLocal();

	for _, editor in ipairs(SE.editors) do
		if ( editor.DiscardLocal ) then
			editor:DiscardLocal();
		end
	end
end

-- Asks before throwing away unsaved work of the active spell, then runs proceed.
function SE.ConfirmDiscard(proceed, what)
	local spellDirty = SE.IsDirty();
	local others = SE.DirtyEditors();

	if ( not spellDirty and #others == 0 ) then
		proceed();
		return;
	end

	local parts = {};

	if ( spellDirty ) then
		if ( SE.cur.isNew ) then
			table.insert(parts, format("spell %d is new and not saved", SE.cur.id));
		else
			table.insert(parts, format("spell %d has %d unsaved field%s", SE.cur.id, SE.ChangeCount(), SE.ChangeCount() == 1 and "" or "s"));
		end
	end

	for _, editor in ipairs(others) do
		table.insert(parts, editor:DirtyText());
	end

	NoggitMessageBox_Show("Unsaved changes", format("Before %s: %s.", what or "switching", table.concat(parts, ", ")), {
		{ text = "Save all", onClick = function()
			SE.SaveAll();
			proceed();
		end },
		{ text = "Discard", onClick = function()
			SE.DiscardLocal();

			for _, editor in ipairs(others) do
				editor:Discard();
			end

			proceed();
		end },
		{ text = "Cancel" },
	});
end

local opening = {};

local function OpenNew(id, answered)
	local row = SE.GetRow(SE.TABLE, id);

	if ( not row ) then
		if ( not answered and GameEditor_QueryDbcRow(SE.TABLE, id) ) then
			opening[id] = true;
			GameEditor_Notify(format("Spell %d is not in this client, asking the server.", id), "info");
		else
			GameEditor_Notify(format("Spell %d does not exist. Spell > New spell creates one.", id), "error");
		end

		return false;
	end

	AddDoc({ id = id, values = row, original = SE.Copy(row), exists = true });
	SE.AddRecent(id);

	if ( not answered ) then
		GameEditor_QueryDbcRow(SE.TABLE, id);
	end

	return true;
end

-- Opens a spell in a new tab, or focuses the tab that already has it. Force reloads that tab from the database.
function SE.Open(id, force)
	id = tonumber(id);

	if ( not id or id <= 0 ) then
		GameEditor_Notify("That is not a valid spell id.", "error");
		return;
	end

	local doc = SE.FindDoc(id);

	if ( not doc ) then
		OpenNew(id);
		return;
	end

	if ( force and not doc.isNew ) then
		local row = SE.GetRow(SE.TABLE, id);

		if ( row ) then
			SE.DiscardSpellLocal(doc);
			row = SE.GetRow(SE.TABLE, id) or row;
			doc.exists = true;
			doc.conflicts = nil;
			doc.remoteChanged = false;
			GameEditor_QueryDbcRow(SE.TABLE, id);

			if ( doc == SE.cur ) then
				ReplaceValues(doc, row, SE.Copy(row));
			else
				doc.values = row;
				doc.original = SE.Copy(row);
			end
		end
	end

	SE.Activate(doc);
	SE.AddRecent(id);
end

function SE.DefaultSpell(id)
	local row = SE.EmptyRow(SE.TABLE, id);
	row["m_name[0]"] = "New spell";
	row.m_castingTimeIndex = 1;
	row.m_rangeIndex = 1;
	row.m_spellIconID = 1;
	row.m_schoolMask = 1;
	row.m_stanceBarOrder = 0;
	row.m_nameFlags = SE.LOCALE_MASK;
	row.m_nameSubtextFlags = SE.LOCALE_MASK;
	row.m_descriptionFlags = SE.LOCALE_MASK;
	row.m_auraDescriptionFlags = SE.LOCALE_MASK;

	for index = 1, 3 do
		row["m_effectChainAmplitude["..(index - 1).."]"] = 1;
		row["m_effectBonusCoefficient["..(index - 1).."]"] = 1;
	end

	return row;
end

-- New spell in its own tab, from defaults or a copy of values.
function SE.NewSpell(fromValues)
	local id = SE.NextId(SE.TABLE);

	while ( SE.FindDoc(id) ) do
		id = id + 1;
		SE.reservedIds[SE.TABLE] = id;
	end

	local values;

	if ( fromValues ) then
		values = SE.FullRow(SE.TABLE, fromValues);
		values.m_id = id;
	else
		values = SE.DefaultSpell(id);
	end

	local copiedFrom = fromValues and tonumber(fromValues.m_id or fromValues.ID);
	AddDoc({ id = id, values = values, original = SE.Copy(values), isNew = true, copiedFrom = copiedFrom });
	SE.AddRecent(id);

	if ( copiedFrom ) then
		GameEditor_Notify(format("Spell %d copied from %d in a new tab, not saved yet. Save writes it to the dbc database.", id, copiedFrom), "info");
	else
		GameEditor_Notify(format("Spell %d created in a new tab, not saved yet. Save writes it to the dbc database.", id), "info");
	end
end

function SE.CopySpell()
	if ( not SE.cur ) then
		GameEditor_Notify("Open a spell first, then copy it.", "error");
		return;
	end

	local values = SE.Copy(SE.cur.values);
	values.m_id = SE.cur.id;
	SE.NewSpell(values);
end

local function DocChanged(doc, taken)
	SE.stamp = SE.stamp + 1;

	if ( doc == SE.cur ) then
		SE.RefreshVisibleGrids();

		for _, column in ipairs(taken) do
			SE.Fire("VALUE_CHANGED", column);
		end
	end

	SE.QueueRefresh();
end

function SE.SaveDoc(doc, confirmed)
	if ( not doc ) then
		return false;
	end

	if ( doc.remoteChanged and not confirmed ) then
		SE.AskConflict(SE.TABLE, doc, function()
			SE.SaveDoc(doc, true);
		end, function(taken)
			DocChanged(doc, taken);

			if ( SE.DocIsDirty(doc) ) then
				SE.SaveDoc(doc, true);
			end
		end);
		return false;
	end

	if ( not DbcEditor_Save ) then
		GameEditor_Notify("DbcEditor_Save is not available in this client build.", "error");
		return false;
	end

	local row = SE.FullRow(SE.TABLE, doc.values);
	row.m_id = doc.id;
	doc.saving = SE.Copy(row);
	SE.pendingSave[doc.id] = true;

	local ok, err = SE.SaveRow(SE.TABLE, doc, row);

	if ( not ok ) then
		SE.pendingSave[doc.id] = nil;
		doc.saving = nil;
		GameEditor_Notify("Saving failed: "..tostring(err), "error");
	end

	SE.QueueRefresh();
	return ok;
end

function SE.Save()
	local cur = SE.cur;

	if ( not cur ) then
		GameEditor_Notify("Open a spell first, there is nothing to save.", "error");
		return;
	end

	if ( SE.pendingSave[cur.id] ) then
		GameEditor_Notify(format("Spell %d is already saving, waiting for the server.", cur.id), "info");
		return;
	end

	if ( not SE.IsDirty() ) then
		GameEditor_Notify(format("Nothing to save, spell %d has no changes.", cur.id), "info");
		return;
	end

	SE.SaveDoc(cur);
end

-- Saves every tab, the active tab's server rows and visual rows, and the server rows kept by the other tabs.
function SE.SaveAll()
	if ( not SE.AnyUnsaved() ) then
		GameEditor_Notify("Nothing to save, no spell tab or row has unsaved changes.", "info");
		return;
	end

	for _, doc in ipairs(SE.docs) do
		if ( SE.DocIsDirty(doc) and not SE.pendingSave[doc.id] ) then
			SE.SaveDoc(doc);
		end

		if ( doc ~= SE.cur and SE.SaveDocWorld ) then
			SE.SaveDocWorld(doc);
		end
	end

	for _, editor in ipairs(SE.DirtyEditors()) do
		editor:Save();
	end
end

-- What would be lost when the documents close, one line per document.
local function UnsavedText(doc)
	local parts = {};
	local name = tostring(doc.values["m_name[0]"] or "");
	local title = name ~= "" and format("%d %s", doc.id, name) or tostring(doc.id);

	if ( doc.isNew ) then
		table.insert(parts, "new, not saved");
	else
		local changed = SE.DocChangeCount(doc);

		if ( changed > 0 ) then
			table.insert(parts, format("%d unsaved field%s", changed, changed == 1 and "" or "s"));
		end
	end

	for _, text in ipairs(SE.DocWorldDirtyParts and SE.DocWorldDirtyParts(doc) or {}) do
		table.insert(parts, text);
	end

	return format("Spell %s: %s", title, table.concat(parts, ", "));
end

local function SaveAndClose(doc)
	doc.closeAfterSave = true;

	if ( SE.SaveDocWorld and not SE.SaveDocWorld(doc) ) then
		doc.closeAfterSave = nil;
	end

	if ( SE.DocIsDirty(doc) and not SE.pendingSave[doc.id] and not SE.SaveDoc(doc) ) then
		doc.closeAfterSave = nil;
	end
end

-- Closes tabs, asks Save, Discard or Cancel once for the ones with unsaved changes. Saved tabs close when the server confirms.
function SE.CloseDocs(list, force)
	local dirty = {};

	for _, doc in ipairs(list or {}) do
		if ( SE.DocIndex(doc) ) then
			if ( not force and SE.DocHasUnsaved(doc) ) then
				table.insert(dirty, doc);
			else
				RemoveDoc(doc);
			end
		end
	end

	if ( #dirty == 0 ) then
		return;
	end

	local lines = {};

	for _, doc in ipairs(dirty) do
		table.insert(lines, UnsavedText(doc));
	end

	local title = #dirty == 1 and "Close spell" or format("Close %d spells", #dirty);
	NoggitMessageBox_Show(title, "These changes are not saved.\n\n"..table.concat(lines, "\n"), {
		{ text = "Save", onClick = function()
			for _, doc in ipairs(dirty) do
				SaveAndClose(doc);
			end
		end },
		{ text = "Discard", onClick = function()
			for _, doc in ipairs(dirty) do
				RemoveDoc(doc);
			end
		end },
		{ text = "Cancel" },
	});
end

function SE.CloseDoc(doc, force)
	doc = doc or SE.cur;

	if ( not doc ) then
		GameEditor_Notify("No spell tab is open.", "info");
		return;
	end

	SE.CloseDocs({ doc }, force);
end

function SE.CloseOtherDocs(keep)
	local list = {};

	for _, doc in ipairs(SE.docs) do
		if ( doc ~= keep ) then
			table.insert(list, doc);
		end
	end

	if ( #list == 0 ) then
		GameEditor_Notify("There are no other spell tabs to close.", "info");
		return;
	end

	SE.CloseDocs(list);
end

function SE.CloseSavedDocs()
	local list = {};

	for _, doc in ipairs(SE.docs) do
		if ( not SE.DocHasUnsaved(doc) and not SE.pendingSave[doc.id] ) then
			table.insert(list, doc);
		end
	end

	if ( #list == 0 ) then
		GameEditor_Notify(#SE.docs == 0 and "No spell tab is open." or "No saved spell tabs to close, every open tab has unsaved changes.", "info");
		return;
	end

	SE.CloseDocs(list);
	GameEditor_Notify(format("Closed %d saved spell tab%s.", #list, #list == 1 and "" or "s"), "info");
end

local function ApplyDoc(doc)
	local row = SE.FullRow(SE.TABLE, doc.values);
	row.m_id = doc.id;
	local ok, err = pcall(DbcEditor_ApplyLocal, SE.TABLE, doc.id, row);
	doc.appliedLocal = ok or doc.appliedLocal;
	return ok, err;
end

function SE.ApplyLocal(quiet)
	local cur = SE.cur;

	if ( not cur ) then
		if ( not quiet ) then
			GameEditor_Notify("Open a spell first, there is nothing to apply.", "error");
		end

		return false;
	end

	if ( not DbcEditor_ApplyLocal ) then
		GameEditor_Notify("DbcEditor_ApplyLocal is not available in this client build.", "error");
		return false;
	end

	local ok, err = ApplyDoc(cur);

	if ( not ok ) then
		GameEditor_Notify("Apply locally failed: "..tostring(err), "error");
		return false;
	end

	if ( not quiet ) then
		GameEditor_Notify(format("Spell %d applied to this client only, nothing was saved to the database. Save to keep it.", cur.id), "info");
	end

	SE.QueueRefresh();
	return true;
end

function SE.Revert()
	local cur = SE.cur;

	if ( not cur ) then
		GameEditor_Notify("Open a spell first, there is nothing to revert.", "error");
		return;
	end

	if ( cur.isNew ) then
		ReplaceValues(cur, SE.Copy(cur.original), cur.original);
		GameEditor_Notify(format("Spell %d reset to its starting values. It is still new and not saved.", cur.id), "info");
		return;
	end

	local wasApplied = cur.appliedLocal;
	SE.DiscardSpellLocal(cur);
	local row = SE.GetRow(SE.TABLE, cur.id) or SE.Copy(cur.original);
	cur.exists = true;
	cur.conflicts = nil;
	cur.remoteChanged = false;
	ReplaceValues(cur, row, SE.Copy(row));
	GameEditor_Notify(format("Spell %d reverted to the saved row%s. Nothing was sent to the server.", cur.id, wasApplied and ", the local apply is undone" or ""), "info");
end

local function AnyOtherNew(doc)
	for _, other in ipairs(SE.docs) do
		if ( other ~= doc and other.isNew ) then
			return true;
		end
	end

	return false;
end

function SE.TakeFreeId(tableName, freeId)
	if ( tonumber(freeId) and tonumber(freeId) > 0 ) then
		SE.reservedIds[tableName] = max(SE.reservedIds[tableName] or 0, tonumber(freeId) - 1);
	end

	return SE.NextId(tableName);
end

local function MoveNewDoc(doc, freeId)
	local oldId, wasApplied = doc.id, doc.appliedLocal;
	local id = SE.TakeFreeId(SE.TABLE, freeId);

	while ( SE.FindDoc(id) ) do
		id = id + 1;
		SE.reservedIds[SE.TABLE] = id;
	end

	doc.id = id;
	doc.values.m_id = id;
	doc.original.m_id = id;
	doc.appliedLocal = false;
	NoggitFeedback_MoveRequest(SE.TABLE, oldId, id);

	for index, existing in ipairs(SE.recent) do
		if ( existing == oldId ) then
			SE.recent[index] = id;
		end
	end

	SE.Fire("RECENT_CHANGED");

	if ( wasApplied ) then
		ApplyDoc(doc);
	end

	if ( doc == SE.cur ) then
		SetCurrent(doc);
	end

	SE.QueueRefresh();
	GameEditor_Notify(format("Spell %d was created by someone else, your new spell is now %d.", oldId, id), "info");
end

SE.On("DBC_EDITOR_RESULT", function(ok, tableName, id, _, conflict, freeId)
	id = tonumber(id);

	if ( SE.Lower(tableName) ~= "spell" or not id ) then
		return;
	end

	SE.pendingSave[id] = nil;
	local doc = SE.FindDoc(id);

	if ( not doc ) then
		SE.QueueRefresh();
		return;
	end

	local saved = doc.saving;
	doc.saving = nil;

	if ( SE.IsOk(ok) ) then
		if ( saved ) then
			GameEditor_FillRow(doc.original, saved);
			doc.conflicts = nil;
			doc.remoteChanged = false;
		end

		doc.isNew = false;
		doc.exists = true;
		doc.resaved = nil;

		if ( not AnyOtherNew(doc) ) then
			SE.reservedIds[SE.TABLE] = nil;
		end

		SE.stamp = SE.stamp + 1;

		if ( doc == SE.cur ) then
			SE.RefreshVisibleGrids();
		end

		SE.Fire("SPELL_SAVED", id, doc);
	elseif ( SE.IsOk(conflict) and doc.isNew ) then
		MoveNewDoc(doc, freeId);

		if ( not SE.SaveDoc(doc, true) ) then
			doc.closeAfterSave = nil;
		end
	elseif ( SE.IsOk(conflict) and not doc.remoteChanged and not doc.resaved and SE.DocIsDirty(doc) ) then
		doc.resaved = true;
		SE.SaveDoc(doc, true);
	else
		doc.closeAfterSave = nil;
		doc.resaved = nil;

		if ( SE.IsOk(conflict) and doc.remoteChanged ) then
			SE.SaveDoc(doc);
		elseif ( SE.IsOk(conflict) ) then
			NoggitFeedback_EndRetry(SE.TABLE, id, format("Spell %d was changed by someone else, check it and save again", id));
		end
	end

	SE.QueueRefresh();
end);

function SE.NotifyRemote(tableName, doc, source, dirty, taken, conflicts)
	local count = SE.VisibleCount(tableName, taken);
	local label = format("%s %d", tableName == SE.TABLE and "spell" or tableName, doc.id);
	local fields = format("%d field%s", count, count == 1 and "" or "s");
	local name = GameEditor_RemoteName(doc);

	if ( #conflicts > 0 ) then
		GameEditor_Notify(format("%s also changed fields you are editing in %s. Save asks which to keep, Revert loads theirs.", name, label), "error");
	elseif ( count == 0 ) then
		return;
	elseif ( source == GAME_EDITOR_UPDATE_QUERY ) then
		GameEditor_Notify(format("Updated %s to the version on the server, %s.", label, fields), "info");
	elseif ( dirty ) then
		GameEditor_Notify(format("%s saved %s, %s merged with your unsaved changes.", name, label, fields), "info");
	else
		GameEditor_Notify(format("%s saved %s, %s updated.", name, label, fields), "info");
	end
end

local function UpdateDoc(doc, source, editor)
	local pending = SE.pendingSave[doc.id];
	local own = pending and doc.saving and (source == GAME_EDITOR_UPDATE_OWN or source == 0);
	doc.resync = nil;

	if ( doc.isNew and not own ) then
		if ( not pending ) then
			MoveNewDoc(doc);
		end

		return;
	end

	local theirs = SE.GetRow(SE.TABLE, doc.id);

	if ( not theirs ) then
		return;
	end

	local dirty, wasApplied = SE.DocIsDirty(doc), doc.appliedLocal;
	local taken, conflicts = GameEditor_RebaseDoc(doc, theirs, own, editor, SE.SameValue);
	doc.exists = true;
	doc.appliedLocal = false;

	if ( own ) then
		doc.saving = nil;
	elseif ( wasApplied and SE.DocIsDirty(doc) ) then
		ApplyDoc(doc);
	end

	DocChanged(doc, taken);

	if ( not own ) then
		SE.NotifyRemote(SE.TABLE, doc, source, dirty, taken, conflicts);
	end
end

SE.On("DBC_RECORD_UPDATED", function(tableName, id, source, editor)
	local doc = SE.Lower(tableName) == "spell" and SE.FindDoc(id);

	if ( doc ) then
		UpdateDoc(doc, tonumber(source) or 0, editor);
	end

	SE.QueueRefresh();
end);

SE.On("DBC_EDITOR_ROW", function(found, tableName, id)
	id = tonumber(id);

	if ( SE.Lower(tableName) ~= "spell" or not id ) then
		return;
	end

	local doc = SE.FindDoc(id);

	if ( opening[id] ) then
		opening[id] = nil;

		if ( not doc ) then
			OpenNew(id, true);
		end
	elseif ( doc and doc.resync and not SE.IsOk(found) ) then
		UpdateDoc(doc, GAME_EDITOR_UPDATE_QUERY);
	end
end);

SE.On("DBC_TABLE_RELOADED", function(tableName)
	if ( SE.Lower(tableName) == "spell" ) then
		for _, doc in ipairs(SE.docs) do
			if ( not doc.isNew ) then
				doc.resync = GameEditor_QueryDbcRow(SE.TABLE, doc.id);
			elseif ( not SE.pendingSave[doc.id] and SE.RowExists(SE.TABLE, doc.id) ) then
				MoveNewDoc(doc);
			elseif ( doc.appliedLocal ) then
				ApplyDoc(doc);
			end
		end
	end

	SE.stamp = SE.stamp + 1;
	SE.RefreshVisibleGrids();
	SE.QueueRefresh();
end);
