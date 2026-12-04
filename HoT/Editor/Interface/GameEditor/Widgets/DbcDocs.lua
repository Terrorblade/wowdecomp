-- DBC rows as editable documents, edits preview through DbcEditor_ApplyLocal and reach the server through DbcEditor_Save.

local Docs = {};
Docs.__index = Docs;

local stores = {};

local function Num(value)
	return tonumber(value) or 0;
end

local function Invoke(name, ...)
	local func = _G[name];

	if ( type(func) ~= "function" ) then
		return false, format("%s is not in this client build yet", name);
	end

	local ok, result = pcall(func, ...);

	if ( not ok ) then
		return false, format("%s failed: %s", name, tostring(result));
	end

	return true, result;
end

local function Copy(source)
	if ( type(source) ~= "table" ) then
		return source;
	end

	local copy = {};

	for key, value in pairs(source) do
		copy[key] = Copy(value);
	end

	return copy;
end

local function Same(a, b)
	if ( type(a) == "number" and type(b) == "number" ) then
		return math.abs(a - b) < 0.00001;
	end

	return tostring(a or "") == tostring(b or "");
end

local function Key(tableName, id)
	return tableName..":"..id;
end

function GameEditor_DbcRow(tableName, id)
	id = tonumber(id);

	if ( not id or id <= 0 ) then
		return nil;
	end

	local ok, row = Invoke("DbcEditor_GetRow", tableName, id);
	return ok and type(row) == "table" and row or nil;
end

function GameEditor_DbcMaxId(tableName)
	local ok, value = Invoke("DbcEditor_GetMaxId", tableName);
	return ok and Num(value) or 0;
end

-- The name column of a table, the localized name when the table has one.
function GameEditor_DbcNameColumn(tableName)
	local ok, schema = Invoke("DbcEditor_GetSchema", tableName);

	for _, column in ipairs(ok and type(schema) == "table" and schema or {}) do
		if ( column.isName ) then
			return column.name;
		end
	end
end

-- label prefixes error messages, tables is a set of the table names this store edits, refs[table][other] lists the columns of other that hold its ids.
function GameEditor_CreateDbcDocs(label, tables, refs)
	local store = setmetatable({ label = label, tables = tables, refs = refs or {}, docs = {}, listeners = {} }, Docs);
	table.insert(stores, store);
	return store;
end

function Docs:OnChanged(func)
	table.insert(self.listeners, func);
end

function Docs:Changed()
	for _, func in ipairs(self.listeners) do
		local ok, err = pcall(func);

		if ( not ok ) then
			GameEditor_Print(self.label..": "..tostring(err), 1, 0.3, 0.3);
		end
	end
end

local function ApplyLocal(tableName, id, values)
	local ok, result = Invoke("DbcEditor_ApplyLocal", tableName, id, values);
	GameEditor_InvalidateDbcList(tableName);
	return ok and result;
end

function Docs:Find(tableName, id)
	id = tonumber(id);
	return id and self.docs[Key(tableName, id)];
end

-- The open document of a row, loaded from the client the first time, nil when the row does not exist.
function Docs:Doc(tableName, id)
	id = tonumber(id);

	if ( not id or id <= 0 ) then
		return nil;
	end

	local doc = self.docs[Key(tableName, id)];

	if ( doc ) then
		return doc;
	end

	local row = GameEditor_DbcRow(tableName, id);

	if ( not row ) then
		return nil;
	end

	doc = { tableName = tableName, id = id, values = row, original = Copy(row) };
	self.docs[Key(tableName, id)] = doc;

	if ( self.queryRows ) then
		GameEditor_QueryDbcRow(tableName, id);
	end

	return doc;
end

function Docs:NextId(tableName, freeId)
	local id = max(GameEditor_DbcMaxId(tableName) + 1, Num(freeId));

	for _, doc in pairs(self.docs) do
		if ( doc.tableName == tableName and doc.id >= id ) then
			id = doc.id + 1;
		end
	end

	return id;
end

-- A new row copied from values, it only exists in this client until it is saved.
function Docs:Create(tableName, values, id, quiet)
	id = id or self:NextId(tableName);
	values = Copy(values or {});
	values.m_id = id;

	local doc = { tableName = tableName, id = id, values = values, original = Copy(values), isNew = true };
	self.docs[Key(tableName, id)] = doc;
	ApplyLocal(tableName, id, values);

	if ( not quiet ) then
		self:Changed();
	end

	return doc;
end

-- Forgets a row made by Create that was never sent, the client keeps whatever was applied to it locally.
function Docs:Drop(doc)
	if ( not doc or not doc.isNew or doc.saving ) then
		return false;
	end

	self.docs[Key(doc.tableName, doc.id)] = nil;
	self:Changed();
	return true;
end

function Docs:IsDirty(doc)
	if ( not doc ) then
		return false;
	end

	if ( doc.isNew ) then
		return true;
	end

	for column, value in pairs(doc.values) do
		if ( not Same(value, doc.original[column]) ) then
			return true;
		end
	end

	return false;
end

function Docs:SetMany(doc, values, quiet)
	local changes = {};
	local any = false;

	for column, value in pairs(values) do
		if ( not Same(doc.values[column], value) ) then
			doc.values[column] = value;
			changes[column] = value;
			any = true;
		end
	end

	if ( any ) then
		ApplyLocal(doc.tableName, doc.id, changes);

		if ( not quiet ) then
			self:Changed();
		end
	end

	return any;
end

function Docs:Dirty(filter)
	local list = {};

	for _, doc in pairs(self.docs) do
		if ( self:IsDirty(doc) and (not filter or filter(doc)) ) then
			table.insert(list, doc);
		end
	end

	table.sort(list, function(a, b)
		if ( a.tableName == b.tableName ) then
			return a.id < b.id;
		end

		return a.tableName < b.tableName;
	end);

	return list;
end

function Docs:AskConflicts(list)
	local lines = {};

	for _, doc in ipairs(list) do
		NoggitFeedback_EndRetry(doc.tableName, doc.id, format("%s %d was changed by someone else, choose which changes to keep", doc.tableName, doc.id));
		table.insert(lines, format("%s also changed %s %d.", GameEditor_RemoteName(doc), doc.tableName, doc.id));

		for _, line in ipairs(GameEditor_ConflictLines(doc.tableName, doc, 4)) do
			table.insert(lines, line);
		end
	end

	NoggitMessageBox_Show("Changed by someone else", table.concat(lines, "\n"), {
		{ text = "Save mine", onClick = function() self:SaveAll(true); end },
		{ text = "Use theirs", onClick = function()
			for _, doc in ipairs(list) do
				GameEditor_TakeTheirs(doc);
				ApplyLocal(doc.tableName, doc.id, doc.values);
			end

			self:Changed();

			if ( #self:Dirty() > 0 ) then
				self:SaveAll(true);
			end
		end },
		{ text = "Cancel" },
	});
end

function Docs:TrackHolders(doc)
	if ( not doc.isNew ) then
		return;
	end

	doc.holders = doc.holders or {};

	for _, other in pairs(self.docs) do
		for _, column in ipairs(self.refs[doc.tableName] and self.refs[doc.tableName][other.tableName] or {}) do
			if ( Num(other.values[column]) == doc.id and (other.isNew or not Same(other.values[column], other.original[column])) ) then
				doc.holders[other] = true;
			end
		end
	end
end

function Docs:Send(doc)
	local base = false;

	if ( not doc.isNew ) then
		base = doc.original;
	end

	local ok, result = Invoke("DbcEditor_Save", doc.tableName, doc.id, doc.values, base);

	if ( not ok or not result ) then
		GameEditor_Notify(format("Could not send %s %d", doc.tableName, doc.id), "error");
		return false;
	end

	doc.saving = Copy(doc.values);
	doc.echoed = false;
	doc.resend = nil;
	return true;
end

function Docs:SaveAll(confirmed)
	local sent, waiting, failed = 0, 0, 0;
	local conflicted = {};

	for _, doc in ipairs(self:Dirty()) do
		if ( doc.remoteChanged and not doc.saving ) then
			table.insert(conflicted, doc);
		end
	end

	if ( #conflicted > 0 and not confirmed ) then
		self:AskConflicts(conflicted);
		return 0;
	end

	local dirty = self:Dirty();

	for _, doc in ipairs(dirty) do
		self:TrackHolders(doc);
	end

	for _, doc in ipairs(dirty) do
		if ( doc.saving ) then
			waiting = waiting + 1;
		elseif ( self:Send(doc) ) then
			sent = sent + 1;
		else
			failed = failed + 1;
		end
	end

	if ( sent == 0 and waiting > 0 ) then
		GameEditor_Notify(format("%d row%s already saving, waiting for the server", waiting, waiting == 1 and " is" or "s are"), "info");
	elseif ( sent == 0 and failed == 0 ) then
		GameEditor_Notify("Nothing to save, no rows have changes", "info");
	end

	self:Changed();
	return sent;
end

function Docs:RevertAll()
	local count = 0;

	for _, doc in ipairs(self:Dirty()) do
		if ( doc.isNew ) then
			self.docs[Key(doc.tableName, doc.id)] = nil;

			if ( self.onDropped ) then
				self.onDropped(doc);
			end
		else
			local ok, reverted = Invoke("DbcEditor_RevertLocal", doc.tableName, doc.id);

			if ( not ok or not reverted ) then
				ApplyLocal(doc.tableName, doc.id, doc.original);
			end

			doc.values = GameEditor_DbcRow(doc.tableName, doc.id) or Copy(doc.original);
			doc.original = Copy(doc.values);
			doc.conflicts = nil;
			doc.remoteChanged = false;
		end

		count = count + 1;
	end

	self:Changed();
	return count;
end

-- Asks before throwing away the unsaved rows, then runs after.
function Docs:ConfirmRevert(after)
	local count = #self:Dirty();

	if ( count == 0 ) then
		GameEditor_Notify("Nothing to revert", "info");
		return;
	end

	NoggitMessageBox_Show("Revert", format("Throw away the changes to %d row%s?", count, count == 1 and "" or "s"), {
		{ text = "Revert", onClick = function()
			local reverted = self:RevertAll();
			GameEditor_Notify(format("Reverted %d row%s, nothing was sent to the server", reverted, reverted == 1 and "" or "s"), "info");

			if ( after ) then
				after();
			end
		end },
		{ text = "Cancel" },
	});
end

-- Events ------------------------------------------------------------------------------------------------

function Docs:Rekey(doc, id)
	local oldId = doc.id;
	self.docs[Key(doc.tableName, oldId)] = nil;
	doc.id = id;
	doc.saving = nil;
	doc.values.m_id = id;
	doc.original.m_id = id;
	self.docs[Key(doc.tableName, id)] = doc;
	ApplyLocal(doc.tableName, id, doc.values);
	NoggitFeedback_MoveRequest(doc.tableName, oldId, id);

	for _, other in pairs(self.docs) do
		local changes = {};

		for _, column in ipairs(self.refs[doc.tableName] and self.refs[doc.tableName][other.tableName] or {}) do
			local held = other.isNew or (doc.holders and doc.holders[other]) or not Same(other.values[column], other.original[column]);

			if ( Num(other.values[column]) == oldId and held ) then
				changes[column] = id;
			end
		end

		if ( next(changes) ) then
			self:SetMany(other, changes, true);
			other.resend = other.saving ~= nil;
		end
	end

	if ( self.onMoved ) then
		self.onMoved(doc, oldId);
	end
end

function Docs:Move(doc, freeId)
	local oldId = doc.id;

	if ( self.moveTogether and self.moveTogether(doc, freeId) ) then
		return;
	end

	local id = self:NextId(doc.tableName, freeId);
	self:Rekey(doc, id);
	GameEditor_Notify(format("%s %d was created by someone else, your new row is now %d", doc.tableName, oldId, id), "info");
end

function Docs:OnResult(ok, tableName, id, _, conflict, freeId)
	local doc = self.tables[tableName] and self:Find(tableName, id);

	if ( not doc or not doc.saving ) then
		return;
	end

	local saved = doc.saving;
	doc.saving = nil;

	if ( ok == true or ok == 1 ) then
		if ( not doc.echoed ) then
			doc.original = saved;
		end

		doc.isNew = false;
		doc.holders = nil;

		if ( doc.resend and self:IsDirty(doc) ) then
			self:Send(doc);
		end
	elseif ( conflict == true or conflict == 1 ) then
		if ( doc.isNew ) then
			self:Move(doc, freeId);
			self:SaveAll();
		elseif ( doc.remoteChanged ) then
			self:SaveAll();
		else
			local message = format("%s %d was changed by someone else and not saved, check it and save again", tableName, doc.id);
			NoggitFeedback_EndRetry(tableName, doc.id, message);
			GameEditor_Notify(message, "error");
		end
	end

	self:Changed();
end

function Docs:Rebase(doc, theirs, own, editor)
	local dirty = self:IsDirty(doc);
	local taken, conflicts = GameEditor_RebaseDoc(doc, theirs, own, editor, Same);

	if ( self:IsDirty(doc) ) then
		ApplyLocal(doc.tableName, doc.id, doc.values);
	end

	if ( own ) then
		doc.echoed = true;
	elseif ( #conflicts > 0 ) then
		GameEditor_Notify(format("%s also changed fields you are editing in %s %d, Save asks which to keep and Revert loads theirs", GameEditor_RemoteName(doc), doc.tableName, doc.id), "error");
	elseif ( dirty and #taken > 0 ) then
		GameEditor_Notify(format("%s %d was changed elsewhere, merged with your unsaved changes", doc.tableName, doc.id), "info");
	end
end

function Docs:OnRecordUpdated(tableName, id, source, editor)
	local doc = self.tables[tableName] and self:Find(tableName, id);

	if ( not doc ) then
		return;
	end

	source = Num(source);
	local own = doc.saving and (source == GAME_EDITOR_UPDATE_OWN or source == 0);
	doc.resync = nil;

	if ( doc.isNew and not own and self.fixedId and self.fixedId(doc) ) then
		doc.isNew = false;
	end

	if ( doc.isNew and not own ) then
		if ( not doc.saving ) then
			self:Move(doc);
			self:Changed();
		end

		return;
	end

	local row = GameEditor_DbcRow(tableName, doc.id);

	if ( row ) then
		self:Rebase(doc, row, own, editor);
	end

	self:Changed();
end

function Docs:OnRowAnswer(found, tableName, id)
	local doc = self.tables[tableName] and self:Find(tableName, id);

	if ( not doc or not doc.resync ) then
		return;
	end

	doc.resync = nil;
	local row = GameEditor_DbcRow(tableName, doc.id);

	if ( row and found ~= true and found ~= 1 ) then
		self:Rebase(doc, row);
		self:Changed();
	end
end

function Docs:OnTableReloaded(tableName)
	if ( not self.tables[tableName] ) then
		return;
	end

	local list = {};

	for _, doc in pairs(self.docs) do
		if ( doc.tableName == tableName ) then
			table.insert(list, doc);
		end
	end

	for _, doc in ipairs(list) do
		local row = GameEditor_DbcRow(tableName, doc.id);

		if ( doc.isNew ) then
			if ( not row ) then
				ApplyLocal(tableName, doc.id, doc.values);
			elseif ( not doc.saving and self:Find(tableName, doc.id) == doc ) then
				self:Move(doc);
			end
		elseif ( self.queryRows or self:IsDirty(doc) ) then
			doc.resync = GameEditor_QueryDbcRow(tableName, doc.id);
		elseif ( row ) then
			GameEditor_FillRow(doc.values, row);
			GameEditor_FillRow(doc.original, row);
		end
	end

	self:Changed();
end

local events = CreateFrame("Frame", "GameEditorDbcDocsEvents");
events:RegisterEvent("DBC_EDITOR_RESULT");
events:RegisterEvent("DBC_RECORD_UPDATED");
events:RegisterEvent("DBC_EDITOR_ROW");
events:RegisterEvent("DBC_TABLE_RELOADED");
events:SetScript("OnEvent", function(_, event, ...)
	for _, store in ipairs(stores) do
		if ( event == "DBC_EDITOR_RESULT" ) then
			store:OnResult(...);
		elseif ( event == "DBC_RECORD_UPDATED" ) then
			store:OnRecordUpdated(...);
		elseif ( event == "DBC_EDITOR_ROW" ) then
			store:OnRowAnswer(...);
		else
			store:OnTableReloaded(...);
		end
	end
end);
