local LIST_KEY = -9223372036854775808;

local Sync = {};
Sync.__index = Sync;

local syncs = {};

local function IsOk(value)
	return value == 1 or value == true;
end

local function Copy(source)
	local copy = {};

	for column, value in pairs(source) do
		copy[column] = value;
	end

	return copy;
end

local function CopyRows(rows)
	local copy = {};

	for index, row in ipairs(rows or {}) do
		copy[index] = Copy(row);
	end

	return copy;
end

local function Same(a, b)
	local x, y = tonumber(a), tonumber(b);

	if ( x and y ) then
		return math.abs(x - y) <= 0.00001 * max(1, math.abs(x));
	end

	return tostring(a == nil and "" or a) == tostring(b == nil and "" or b);
end

local function ValueId(value)
	local number = tonumber(value);

	if ( number ) then
		return format(number == floor(number) and "%.0f" or "%.5g", number);
	end

	return string.lower(tostring(value == nil and "" or value));
end

local function MergedColumns(data, key, ignore)
	local keyColumn = key ~= 0 and string.lower(data.keyColumn or "") or nil;
	local columns, ids = {}, {};
	local keyed = false;

	for _, column in ipairs(data.columns or {}) do
		local own = string.lower(column.name) ~= keyColumn;
		keyed = keyed or column.key;

		if ( own and not (ignore and ignore[column.name]) ) then
			table.insert(columns, column.name);
		end

		if ( own and column.key ) then
			table.insert(ids, column.name);
		end
	end

	return columns, keyed and ids or columns;
end

local function RowId(row, columns)
	local parts = {};

	for index, column in ipairs(columns) do
		parts[index] = ValueId(row[column]);
	end

	return table.concat(parts, "\001");
end

local function IndexRows(rows, columns)
	local ids, byId, count = {}, {}, {};

	for index, row in ipairs(rows or {}) do
		local id = RowId(row, columns);
		count[id] = (count[id] or 0) + 1;

		if ( count[id] > 1 ) then
			id = id.."\002"..count[id];
		end

		ids[index] = id;
		byId[id] = row;
	end

	return ids, byId;
end

function GameEditor_WorldRowIds(data, key, rows)
	local _, idColumns = MergedColumns(data, key);
	return IndexRows(rows, idColumns);
end

local function Unchanged(a, b, columns)
	for _, column in ipairs(columns) do
		if ( a[column] ~= nil and not Same(a[column], b[column]) ) then
			return false;
		end
	end

	return true;
end

local function RowLabel(row, data, idColumns)
	local parts = {};

	for _, column in ipairs(idColumns) do
		if ( #parts < 3 and tostring(row[column] or "") ~= "" ) then
			table.insert(parts, column.." "..GameEditor_ValueText(row[column]));
		end
	end

	return table.concat(parts, ", ");
end

function GameEditor_MergeWorldRows(data, key, base, mine, preferTheirs, ignore)
	local columns, idColumns = MergedColumns(data, key, ignore);
	local theirIds, theirs = IndexRows(data.rows, idColumns);
	local mineIds, mineById = IndexRows(mine, idColumns);
	local _, baseById = IndexRows(base, idColumns);
	local rows, conflicts = {}, {};

	for index, id in ipairs(theirIds) do
		local their, own, old = theirs[id], mineById[id], baseById[id];

		if ( own ) then
			local row = Copy(their);

			for column in pairs(ignore or {}) do
				if ( own[column] ~= nil ) then
					row[column] = own[column];
				end
			end

			for _, column in ipairs(columns) do
				local value = own[column];

				if ( value ~= nil and not Same(value, their[column]) and not (old and Same(value, old[column])) ) then
					if ( old and Same(their[column], old[column]) ) then
						row[column] = value;
					else
						table.insert(conflicts, { row = RowLabel(their, data, idColumns), column = column, mine = value, theirs = their[column] });
						row[column] = preferTheirs and their[column] or value;
					end
				end
			end

			table.insert(rows, row);
		elseif ( not old ) then
			table.insert(rows, Copy(their));
		elseif ( not Unchanged(old, their, columns) ) then
			table.insert(conflicts, { row = RowLabel(their, data, idColumns), removedByMe = true });

			if ( preferTheirs ) then
				table.insert(rows, Copy(their));
			end
		end
	end

	for index, id in ipairs(mineIds) do
		if ( not theirs[id] ) then
			local own, old = mineById[id], baseById[id];

			if ( not old ) then
				table.insert(rows, Copy(own));
			elseif ( not Unchanged(own, old, columns) ) then
				table.insert(conflicts, { row = RowLabel(own, data, idColumns), removedByThem = true });

				if ( not preferTheirs ) then
					table.insert(rows, Copy(own));
				end
			end
		end
	end

	return rows, conflicts;
end

local function ConflictText(tableName, conflicts, limit)
	local lines = {};

	for index, conflict in ipairs(conflicts) do
		if ( index > limit ) then
			table.insert(lines, format("and %d more", #conflicts - index + 1));
			break;
		end

		local prefix = conflict.row ~= "" and conflict.row..", " or "";

		if ( conflict.removedByMe ) then
			table.insert(lines, conflict.row..": you removed it, they changed it");
		elseif ( conflict.removedByThem ) then
			table.insert(lines, conflict.row..": they removed it, you changed it");
		else
			table.insert(lines, format("%s%s: yours %s, theirs %s", prefix, GameEditor_FieldLabel(tableName, conflict.column), GameEditor_ValueText(conflict.mine), GameEditor_ValueText(conflict.theirs)));
		end
	end

	return table.concat(lines, "\n");
end

local function EntryId(tableName, key)
	return string.lower(tostring(tableName or "")).."\001"..format("%.0f", tonumber(key) or 0);
end

local function EntryLabel(entry)
	return entry.key == 0 and entry.table or format("%s %s", entry.table, ValueId(entry.key));
end

function GameEditor_CreateWorldSync(options)
	local sync = setmetatable({ options = options, entries = {} }, Sync);
	table.insert(syncs, sync);
	return sync;
end

function Sync:Entry(tableName, key, create)
	local id = EntryId(tableName, key);
	local entry = self.entries[id];

	if ( not entry and create ) then
		entry = { id = id, table = string.lower(tableName), key = tonumber(key) or 0 };
		self.entries[id] = entry;
	end

	return entry;
end

function Sync:Data(tableName, key)
	local entry = self:Entry(tableName, key);
	return entry and entry.data;
end

function Sync:Invoke(name, ...)
	local func = self.options[name];

	if ( not func ) then
		return nil;
	end

	local ok, result = pcall(func, ...);

	if ( not ok ) then
		GameEditor_Print("Server tables: "..tostring(result), 1, 0.3, 0.3);
		return nil;
	end

	return result;
end

function Sync:IsOpen(entry)
	return self:Invoke("open", entry.table, entry.key);
end

function Sync:Query(tableName, key, replace)
	if ( not WorldTable_Query ) then
		return false;
	end

	local entry = self:Entry(tableName, key, true);
	entry.replace = entry.replace or replace;
	local ok, sent = pcall(WorldTable_Query, entry.table, entry.key);
	return ok and (sent == 1 or sent == true);
end

function Sync:Reverted(tableName, key)
	local entry = self:Entry(tableName, key);

	if ( entry and entry.stale ) then
		return self:Query(tableName, key, true);
	end

	return false;
end

function Sync:Send(entry, rows, version)
	if ( not WorldTable_Save ) then
		return false;
	end

	local columns = entry.pending.columns;
	local ok, sent;

	if ( columns ) then
		ok, sent = pcall(WorldTable_Save, entry.table, entry.key, columns, rows, version);
	else
		ok, sent = pcall(WorldTable_Save, entry.table, entry.key, rows, version);
	end

	if ( not ok or not (sent == 1 or sent == true) ) then
		entry.pending = nil;
		return false, not ok and sent or nil;
	end

	return true;
end

function Sync:Save(tableName, key, columns, rows)
	local entry = self:Entry(tableName, key, true);
	entry.pending = { columns = columns or (entry.data and entry.data.columns), rows = CopyRows(rows) };
	return self:Send(entry, rows, entry.data and entry.data.version or 0);
end

function Sync:Failed(entry, message)
	entry.pending = nil;
	self:Invoke("onResult", false, entry.table, entry.key, message);

	if ( entry.skipped ) then
		entry.skipped = nil;
		self:Query(entry.table, entry.key);
	end
end

function Sync:Ask(entry, data, pending, conflicts)
	local message = format("%s was changed by someone else, choose which changes to keep", EntryLabel(entry));
	local base = entry.data;
	entry.stale = true;
	self:Failed(entry, message);
	NoggitFeedback_EndRetry(entry.table, entry.key, message);

	local function Resend(preferTheirs)
		if ( entry.pending or entry.data ~= base or self.entries[entry.id] ~= entry ) then
			GameEditor_Notify(format("%s moved on in the meantime, save again", EntryLabel(entry)), "info");
			return;
		end

		local rows = GameEditor_MergeWorldRows(data, entry.key, base.rows, pending.rows, preferTheirs, self.options.ignore);
		entry.pending = pending;

		if ( not self:Send(entry, rows, data.version) ) then
			GameEditor_Notify(format("Could not send %s", EntryLabel(entry)), "error");
		end
	end

	NoggitMessageBox_Show("Changed by someone else", format("%s also changed %s.\n\n%s", entry.by or "Someone else", EntryLabel(entry), ConflictText(entry.table, conflicts, 8)), {
		{ text = "Save mine", onClick = function() Resend(false); end },
		{ text = "Use theirs", onClick = function() Resend(true); end },
		{ text = "Cancel" },
	});
end

function Sync:Resolve(entry, data)
	local pending = entry.pending;
	pending.resolving = nil;
	local rows, conflicts = GameEditor_MergeWorldRows(data, entry.key, entry.data.rows, pending.rows, false, self.options.ignore);

	if ( #conflicts > 0 ) then
		self:Ask(entry, data, pending, conflicts);
	elseif ( not self:Send(entry, rows, data.version) ) then
		self:Failed(entry, format("Could not send %s", EntryLabel(entry)));
	end
end

function Sync:Deliver(entry, data)
	local mine = entry.data and not entry.replace and self:Invoke("rows", entry.table, entry.key) or nil;
	local changed = entry.data and entry.data.version ~= data.version;
	local rows = mine;
	local kept = false;

	if ( mine ) then
		local conflicts;
		rows, conflicts = GameEditor_MergeWorldRows(data, entry.key, entry.sent or entry.data.rows, mine, false, self.options.ignore);
		kept = #conflicts > 0;

		if ( kept and entry.by and entry.notifiedVersion ~= data.version ) then
			entry.notifiedVersion = data.version;
			GameEditor_Notify(format("%s also changed what you are editing in %s. Save asks which to keep, Revert loads theirs.", entry.by, EntryLabel(entry)), "error");
		end
	else
		rows = CopyRows(data.rows);
	end

	if ( kept ) then
		entry.stale = true;
		self:Invoke("onRows", entry.table, entry.key, entry.data);
		return;
	end

	local by = entry.by;
	entry.data = data;
	entry.sent, entry.stale, entry.replace, entry.by = nil, nil, nil, nil;
	self:Invoke("onRows", entry.table, entry.key, data, rows, nil, mine ~= nil);

	if ( by and changed and entry.key ~= LIST_KEY ) then
		GameEditor_Notify(format(mine and "%s saved %s, merged with your unsaved changes." or "%s saved %s, updated here.", by, EntryLabel(entry)), "info");
	end
end

function Sync:OnRows(tableName, key, ok, message)
	local entry = self:Entry(tableName, key);

	if ( not entry ) then
		return;
	end

	local valid, data = pcall(WorldTable_GetRows, entry.table, entry.key);
	data = IsOk(ok) and valid and type(data) == "table" and data or nil;

	if ( not data ) then
		message = message and message ~= "" and message or "the server could not read the rows";

		if ( entry.pending and entry.pending.resolving ) then
			self:Failed(entry, message);
		end

		self:Invoke("onRows", entry.table, entry.key, nil, nil, message);
		return;
	end

	if ( entry.pending ) then
		if ( entry.pending.resolving ) then
			self:Resolve(entry, data);
		else
			entry.skipped = true;
			self:Invoke("onRows", entry.table, entry.key, entry.data or data);
		end

		return;
	end

	self:Deliver(entry, data);

	if ( not entry.pending and not self:IsOpen(entry) ) then
		self.entries[entry.id] = nil;
	end
end

function Sync:OnResult(ok, tableName, key, message, conflict)
	local entry = self:Entry(tableName, key);

	if ( not entry ) then
		return;
	end

	local pending = entry.pending;

	if ( not pending ) then
		if ( IsOk(ok) and entry.data ) then
			if ( self:IsOpen(entry) ) then
				self:Query(entry.table, entry.key);
			else
				self.entries[entry.id] = nil;
			end
		end
	elseif ( IsOk(ok) ) then
		entry.pending, entry.skipped, entry.stale, entry.by = nil, nil, nil, nil;
		entry.sent = pending.rows;
		self:Invoke("onResult", true, entry.table, entry.key, message);
	elseif ( IsOk(conflict) and entry.data ) then
		pending.resolving = true;

		if ( not self:Query(entry.table, entry.key) ) then
			self:Failed(entry, message);
		end
	else
		self:Failed(entry, message);
	end
end

function Sync:OnChanged(tableName, key, editor)
	tableName = string.lower(tostring(tableName or ""));
	key = tonumber(key);
	local list = {};

	for _, entry in pairs(self.entries) do
		if ( entry.table == tableName and (entry.data or entry.pending) ) then
			local first = entry.data and entry.data.rows[1];

			if ( entry.key == key or entry.key == LIST_KEY or (first and tonumber(first[entry.data.keyColumn]) == key) ) then
				table.insert(list, entry);
			end
		end
	end

	for _, entry in ipairs(list) do
		entry.by = editor and editor ~= "" and editor or "Someone else";

		if ( entry.pending ) then
			entry.skipped = true;
		elseif ( self:IsOpen(entry) ) then
			self:Query(entry.table, entry.key);
		else
			self.entries[entry.id] = nil;
		end
	end
end

local events = CreateFrame("Frame", "GameEditorWorldSyncEvents");
events:RegisterEvent("WORLD_TABLE_ROWS");
events:RegisterEvent("WORLD_TABLE_RESULT");
events:RegisterEvent("WORLD_TABLE_CHANGED");
events:SetScript("OnEvent", function(_, event, ...)
	for _, sync in ipairs(syncs) do
		if ( event == "WORLD_TABLE_ROWS" ) then
			sync:OnRows(...);
		elseif ( event == "WORLD_TABLE_RESULT" ) then
			sync:OnResult(...);
		else
			sync:OnChanged(...);
		end
	end
end);
