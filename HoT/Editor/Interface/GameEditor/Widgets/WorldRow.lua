-- One row of a world table per key, read through WorldTable_Query and written through WorldTable_Save.

local Row = {};
Row.__index = Row;

local function Copy(source)
	if ( type(source) ~= "table" ) then
		return source;
	end

	local copy = {};

	for key, value in pairs(source) do
		copy[key] = value;
	end

	return copy;
end

local function Same(a, b)
	if ( tonumber(a) and tonumber(b) ) then
		return math.abs(tonumber(a) - tonumber(b)) < 0.00001;
	end

	return tostring(a or "") == tostring(b or "");
end

-- onChange(row) runs after every load, edit and save result.
function GameEditor_CreateWorldRow(tableName, onChange)
	local row = setmetatable({ tableName = tableName, onChange = onChange }, Row);
	row.sync = GameEditor_CreateWorldSync({
		open = function(_, key) return row.key == key; end,
		rows = function(_, key)
			if ( row.key == key and row.loaded and row:IsDirty() ) then
				return row.values and { row.values } or {};
			end
		end,
		onRows = function(_, key, data, merged, message) row:OnRows(key, data, merged, message); end,
		onResult = function(ok, _, key) row:OnResult(ok, key); end,
	});
	return row;
end

function Row:Changed()
	if ( self.onChange ) then
		local ok, err = pcall(self.onChange, self);

		if ( not ok ) then
			GameEditor_Print(self.tableName..": "..tostring(err), 1, 0.3, 0.3);
		end
	end
end

function Row:Load(key)
	key = tonumber(key);
	self.key = key;
	self.values, self.original, self.columns = nil, nil, nil;
	self.loaded, self.saving, self.error = false, false, nil;

	if ( key ) then
		if ( not self.sync:Query(self.tableName, key) ) then
			self.error = "Could not ask the server";
		end
	end

	self:Changed();
end

function Row:Exists()
	return self.values ~= nil;
end

function Row:Create(defaults)
	if ( not self.loaded or self.values ) then
		return;
	end

	local values = {};

	for _, column in ipairs(self.columns or {}) do
		values[column.name] = column.type == "string" and "" or 0;
	end

	for column, value in pairs(defaults or {}) do
		values[column] = value;
	end

	values[self.keyColumn] = self.key;
	self.values = values;
	self:Changed();
end

function Row:Remove()
	self.values = nil;
	self:Changed();
end

function Row:Set(column, value)
	if ( self.values and not Same(self.values[column], value) ) then
		self.values[column] = value;
		self:Changed();
	end
end

function Row:IsDirty()
	if ( (self.values == nil) ~= (self.original == nil) ) then
		return true;
	end

	for column, value in pairs(self.values or {}) do
		if ( not Same(value, self.original[column]) ) then
			return true;
		end
	end

	return false;
end

function Row:Revert()
	self.values = Copy(self.original);
	self.sync:Reverted(self.tableName, self.key);
	self:Changed();
end

function Row:Save()
	if ( not self.loaded or self.saving or not self:IsDirty() ) then
		return false;
	end

	local list = {};
	local out = {};

	for _, column in ipairs(self.columns or {}) do
		table.insert(list, { name = column.name, type = column.type });

		if ( self.values ) then
			local value = self.values[column.name];
			out[column.name] = column.type == "string" and tostring(value or "") or (tonumber(value) or 0);
		end
	end

	if ( not self.sync:Save(self.tableName, self.key, list, self.values and { out } or {}) ) then
		GameEditor_Notify(format("Could not send %s %d", self.tableName, self.key), "error");
		return false;
	end

	self.saving = true;
	self:Changed();
	return true;
end

function Row:OnRows(key, data, merged, message)
	if ( key ~= self.key ) then
		return;
	end

	if ( not data ) then
		self.error = message;
	elseif ( merged ) then
		self.columns = data.columns or {};
		self.keyColumn = data.keyColumn;
		self.values = merged[1];
		self.original = data.rows[1] and Copy(data.rows[1]) or nil;
		self.loaded = true;
		self.error = nil;
	end

	self:Changed();
end

function Row:OnResult(ok, key)
	if ( key ~= self.key ) then
		return;
	end

	self.saving = false;

	if ( ok ) then
		self.sync:Query(self.tableName, key);
	end

	self:Changed();
end
