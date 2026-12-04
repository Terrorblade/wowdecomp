-- Lights workspace data, every touched Light, LightParams, band and LightSkybox row is a document that previews through DbcEditor_ApplyLocal and saves through DbcEditor_Save.

GameEditorLight = GameEditorLight or {};
local LE = GameEditorLight;

LE.DAY = 2880;
LE.INT_BANDS = 18;
LE.FLOAT_BANDS = 6;
LE.MAX_KEYS = 16;
LE.SLOTS = 8;
LE.YARD = 36;

LE.TABLES = { Light = true, LightParams = true, LightIntBand = true, LightFloatBand = true, LightSkybox = true };

-- Slots 0 to 3 are picked by DayNight from the water and storm state, 4 to 7 only through a screen effect.
LE.SLOT_NAMES = {
	[0] = "Clear",
	[1] = "Clear underwater",
	[2] = "Storm",
	[3] = "Storm underwater",
	[4] = "Death",
	[5] = "Unknown 5",
	[6] = "Unknown 6",
	[7] = "Unknown 7",
};

LE.SLOT_TIPS = {
	[0] = "Used above water in clear weather",
	[1] = "Used while the camera is under water",
	[2] = "Blended in by weather intensity",
	[3] = "Blended in by weather intensity under water",
	[4] = "Picked by the death screen effect, only read from the map default light",
	[5] = "Picked by a screen effect that asks for slot 5, only read from the map default light",
	[6] = "Picked by a screen effect that asks for slot 6, only read from the map default light",
	[7] = "Picked by a screen effect that asks for slot 7, only read from the map default light",
};

-- Order of DayNight::LoadLightingBands.
LE.INT_BAND_NAMES = {
	[0] = "Diffuse",
	[1] = "Ambient",
	[2] = "Sky top",
	[3] = "Sky middle",
	[4] = "Sky band 1",
	[5] = "Sky band 2",
	[6] = "Sky smog",
	[7] = "Fog",
	[8] = "Shadow opacity",
	[9] = "Sun",
	[10] = "Sun halo",
	[11] = "Cloud emissive",
	[12] = "Cloud layer 1 ambient",
	[13] = "Cloud layer 2 ambient",
	[14] = "Ocean close",
	[15] = "Ocean far",
	[16] = "River close",
	[17] = "River far",
};

LE.FLOAT_BAND_NAMES = {
	[0] = "Fog end",
	[1] = "Fog start scalar",
	[2] = "Glow",
	[3] = "Cloud density",
	[4] = "Unknown 4",
	[5] = "Unknown 5",
};

LE.FLOAT_BAND_TIPS = {
	[0] = "Fog end distance in DBC units, 36 units are one yard",
	[1] = "Where the fog starts as a fraction of the fog end, clamped to -1 .. 1",
	[2] = "Read into the light state, its use is not known",
	[3] = "Cloud density",
	[4] = "Read into the light state, its use is not known",
	[5] = "Read into the light state, its use is not known",
};

LE.COORDS = { "m_gameCoords[0]", "m_gameCoords[1]", "m_gameCoords[2]" };

LE.store = GameEditor_CreateDbcDocs("Light editor", LE.TABLES, {
	LightParams = { Light = { "m_lightParamsID[0]", "m_lightParamsID[1]", "m_lightParamsID[2]", "m_lightParamsID[3]", "m_lightParamsID[4]", "m_lightParamsID[5]", "m_lightParamsID[6]", "m_lightParamsID[7]" } },
	LightSkybox = { LightParams = { "m_lightSkyboxID" } },
});
LE.store.queryRows = true;

function LE.Copy(source)
	local copy = {};

	for key, value in pairs(source or {}) do
		copy[key] = value;
	end

	return copy;
end

function LE.Same(a, b)
	if ( type(a) == "number" and type(b) == "number" ) then
		return abs(a - b) < 0.00001;
	end

	return tostring(a or "") == tostring(b or "");
end

function LE.SlotColumn(slot)
	return "m_lightParamsID["..slot.."]";
end

function LE.IntBandId(paramsId, band)
	return paramsId * LE.INT_BANDS - (LE.INT_BANDS - 1) + band;
end

function LE.FloatBandId(paramsId, band)
	return paramsId * LE.FLOAT_BANDS - (LE.FLOAT_BANDS - 1) + band;
end

function LE.FormatTime(time)
	time = floor(tonumber(time) or 0);
	local minutes = floor(time / 2);
	local text = format("%02d:%02d", floor(minutes / 60), mod(minutes, 60));

	if ( mod(time, 2) == 1 ) then
		text = text..":30";
	end

	return text;
end

-- "HH:MM" or "HH:MM:30" to half minutes, nil when the text is not a time.
function LE.ParseTime(text)
	local hours, minutes, seconds = string.match(text or "", "^%s*(%d+):(%d+):?(%d*)%s*$");

	if ( not hours ) then
		return nil;
	end

	local time = (tonumber(hours) * 60 + tonumber(minutes)) * 2;

	if ( tonumber(seconds) and tonumber(seconds) >= 30 ) then
		time = time + 1;
	end

	return max(0, min(LE.DAY - 1, time));
end

-- Colors are stored as 0x00RRGGBB.
function LE.SplitColor(value)
	value = tonumber(value) or 0;

	if ( value < 0 ) then
		value = value + 4294967296;
	end

	return mod(floor(value / 65536), 256), mod(floor(value / 256), 256), mod(value, 256);
end

function LE.JoinColor(r, g, b)
	return floor(r + 0.5) * 65536 + floor(g + 0.5) * 256 + floor(b + 0.5);
end

-- Listeners -------------------------------------------------------------------------------------------

function LE.OnChanged(func)
	LE.store:OnChanged(func);
end

function LE.Changed()
	LE.store:Changed();
end

-- Rows and documents ------------------------------------------------------------------------------------

function LE.GetRow(tableName, id)
	if ( not DbcEditor_GetRow or not id ) then
		return nil;
	end

	local ok, row = pcall(DbcEditor_GetRow, tableName, id);

	if ( ok and type(row) == "table" ) then
		return row;
	end
end

function LE.MaxId(tableName)
	if ( not DbcEditor_GetMaxId ) then
		return 0;
	end

	local ok, value = pcall(DbcEditor_GetMaxId, tableName);
	return ok and tonumber(value) or 0;
end

function LE.FindDoc(tableName, id)
	return LE.store:Find(tableName, id);
end

-- The open document of a row, loaded from the client the first time, nil when the row does not exist.
function LE.Doc(tableName, id)
	return LE.store:Doc(tableName, id);
end

-- Values of a row without opening it.
function LE.Values(tableName, id)
	local doc = LE.FindDoc(tableName, id);

	if ( doc ) then
		return doc.values;
	end

	return LE.GetRow(tableName, tonumber(id));
end

-- A new row that only exists in this client until it is saved.
function LE.CreateDoc(tableName, id, values)
	return LE.store:Create(tableName, values, id, true);
end

function LE.IsDirty(doc)
	return LE.store:IsDirty(doc);
end

-- Writes the changed columns into the document and the live client row.
function LE.SetMany(doc, values, quiet)
	return LE.store:SetMany(doc, values, quiet);
end

function LE.Set(doc, column, value, quiet)
	return LE.store:SetMany(doc, { [column] = value }, quiet);
end

function LE.DirtyDocs(filter)
	return LE.store:Dirty(filter);
end

function LE.DirtyCount()
	return #LE.store:Dirty();
end

function LE.SaveAll()
	return LE.store:SaveAll();
end

function LE.RevertAll()
	return LE.store:RevertAll();
end

-- A row the server never had stays in the client, the editor stops tracking it and a new light moves off every map.
LE.store.onDropped = function(doc)
	if ( doc.tableName == "Light" ) then
		pcall(DbcEditor_ApplyLocal, "Light", doc.id, { m_continentID = -1 });
	end
end;

-- New rows ----------------------------------------------------------------------------------------------

-- A params id whose 18 int band and 6 float band ids are all past the loaded tables.
function LE.NextParamsId()
	local id = LE.MaxId("LightParams") + 1;
	id = max(id, ceil(LE.MaxId("LightIntBand") / LE.INT_BANDS) + 1);
	id = max(id, ceil(LE.MaxId("LightFloatBand") / LE.FLOAT_BANDS) + 1);
	return id;
end

-- Copies a LightParams row with its bands into a new params id, source 0 makes an empty set.
function LE.CopyParams(source)
	source = tonumber(source) or 0;
	local id = LE.NextParamsId();
	local row = source > 0 and LE.Values("LightParams", source);

	LE.CreateDoc("LightParams", id, row or { m_glow = 0.5, m_waterShallowAlpha = 0.5, m_waterDeepAlpha = 1, m_oceanShallowAlpha = 0.75, m_oceanDeepAlpha = 1 });

	for band = 0, LE.INT_BANDS - 1 do
		local values = source > 0 and LE.Values("LightIntBand", LE.IntBandId(source, band));
		LE.CreateDoc("LightIntBand", LE.IntBandId(id, band), values or { m_num = 0 });
	end

	for band = 0, LE.FLOAT_BANDS - 1 do
		local values = source > 0 and LE.Values("LightFloatBand", LE.FloatBandId(source, band));
		LE.CreateDoc("LightFloatBand", LE.FloatBandId(id, band), values or { m_num = 0 });
	end

	return id;
end

-- The band row of a params set, created empty when create is set and it is missing.
function LE.BandDoc(tableName, paramsId, band, create)
	paramsId = tonumber(paramsId) or 0;

	if ( paramsId <= 0 ) then
		return nil;
	end

	local id = tableName == "LightIntBand" and LE.IntBandId(paramsId, band) or LE.FloatBandId(paramsId, band);
	local doc = LE.Doc(tableName, id);

	if ( not doc and create ) then
		doc = LE.CreateDoc(tableName, id, { m_num = 0 });
	end

	return doc;
end

-- Band keys ----------------------------------------------------------------------------------------------

function LE.GetKeys(values)
	local keys = {};
	local count = min(LE.MAX_KEYS, max(0, tonumber(values and values.m_num) or 0));

	for i = 0, count - 1 do
		table.insert(keys, { time = tonumber(values["m_time["..i.."]"]) or 0, value = tonumber(values["m_data["..i.."]"]) or 0 });
	end

	return keys;
end

function LE.SortKeys(keys)
	table.sort(keys, function(a, b) return a.time < b.time; end);
	return keys;
end

function LE.SetKeys(doc, keys)
	LE.SortKeys(keys);
	local values = { m_num = min(#keys, LE.MAX_KEYS) };

	for i = 0, LE.MAX_KEYS - 1 do
		local key = keys[i + 1];
		values["m_time["..i.."]"] = key and floor(key.time) or 0;
		values["m_data["..i.."]"] = key and key.value or 0;
	end

	LE.SetMany(doc, values);
end

-- Same pick of the two keys and the blend as GetBandTimeRange.
function LE.BandRange(keys, time)
	local count = #keys;

	for index = 1, count do
		local start = keys[index].time;
		local nextIndex = mod(index, count) + 1;
		local finish = keys[nextIndex].time;

		if ( finish > start ) then
			if ( time >= start and time <= finish ) then
				return index, nextIndex, (time - start) / (finish - start);
			end
		elseif ( time <= finish or time >= start ) then
			finish = finish + LE.DAY;

			if ( time < start ) then
				time = time + LE.DAY;
			end

			return index, nextIndex, (time - start) / max(1, finish - start);
		end
	end

	return 1, 1, 0;
end

function LE.InterpColor(keys, time)
	if ( #keys == 0 ) then
		return 0, 0, 0;
	end

	local from, to, t = LE.BandRange(keys, time);
	local r1, g1, b1 = LE.SplitColor(keys[from].value);
	local r2, g2, b2 = LE.SplitColor(keys[to].value);
	return r1 + (r2 - r1) * t, g1 + (g2 - g1) * t, b1 + (b2 - b1) * t;
end

function LE.InterpFloat(keys, time)
	if ( #keys == 0 ) then
		return 0;
	end

	local from, to, t = LE.BandRange(keys, time);
	return keys[from].value + (keys[to].value - keys[from].value) * t;
end

local PER_SET = { LightParams = 1, LightIntBand = LE.INT_BANDS, LightFloatBand = LE.FLOAT_BANDS };

local function ParamsSet(doc)
	return PER_SET[doc.tableName] and floor((doc.id - 1) / PER_SET[doc.tableName]) + 1;
end

LE.store.fixedId = function(doc)
	local params = doc.tableName ~= "LightParams" and LE.FindDoc("LightParams", ParamsSet(doc));
	return PER_SET[doc.tableName] and doc.tableName ~= "LightParams" and not (params and params.isNew);
end;

LE.store.moveTogether = function(doc, freeId)
	local perSet = PER_SET[doc.tableName];
	local source = ParamsSet(doc);

	if ( not source ) then
		return false;
	end

	local id = max(LE.NextParamsId(), ceil(((tonumber(freeId) or 1) - 1) / perSet) + 1);

	for tableName, count in pairs(PER_SET) do
		for index = 1, count do
			local own = LE.FindDoc(tableName, (source - 1) * count + index);

			if ( own and own.isNew ) then
				LE.store:Rekey(own, (id - 1) * count + index);
			end
		end
	end

	GameEditor_Notify(format("LightParams %d was created by someone else, your new params are now %d", source, id), "info");
	return true;
end;
