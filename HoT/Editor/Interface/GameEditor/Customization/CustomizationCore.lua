-- Customizations workspace data: CharSections rows grouped into the choices a race has, retail names, the previewed look and looks shown on units in the world.

GameEditorCustomization = GameEditorCustomization or {};
local CE = GameEditorCustomization;
local ME = GameEditorModel;
local DE = GameEditorDisplay;
local Common = GameEditorObject;
local Data = GameEditorData;

CE.store = GameEditor_CreateDbcDocs("Customization editor", { CharSections = true, CharHairGeosets = true });
CE.store.onMoved = function(doc, oldId)
	if ( doc.tableName == "CharSections" and CE.state.rowId == oldId ) then
		CE.state.rowId = doc.id;
	end
end;

local Num = ME.Num;
CE.Num = Num;

CE.SKIN, CE.FACE, CE.FACIAL, CE.HAIR, CE.UNDERWEAR = 0, 1, 2, 3, 4;
CE.SECTIONS = { [0] = "Skin", [1] = "Face", [2] = "Facial hair", [3] = "Hair", [4] = "Underwear" };
CE.TABS = { 0, 1, 3, 2, 4 };
CE.SEXES = { [0] = "Male", [1] = "Female" };

-- What each texture column feeds, per section.
CE.TEXTURES = {
	[0] = { "Body skin", "Extra skin (fur)", "Unused" },
	[1] = { "Lower face", "Upper face", "Unused" },
	[2] = { "Lower face", "Upper face", "Unused" },
	[3] = { "Hair (model)", "Scalp lower", "Scalp upper" },
	[4] = { "Pelvis", "Torso", "Unused" },
};

-- What the variation and color index of a row stand for, per section.
CE.AXES = {
	[0] = { "Unused, always 0", "Skin color" },
	[1] = { "Face", "Skin color" },
	[2] = { "Facial hair", "Hair color" },
	[3] = { "Hair style", "Hair color" },
	[4] = { "Unused, always 0", "Skin color" },
};

CE.FLAGS = {
	{ bit = 0, name = "Player", tooltip = "Character creation offers it" },
	{ bit = 1, name = "Barber shop", tooltip = "The barber shop offers it" },
	{ bit = 2, name = "Death knight", tooltip = "Only death knights get it" },
	{ bit = 3, name = "NPC only", tooltip = "Never offered to players, NPC looks can use it" },
	{ bit = 4, name = "Death knight too", tooltip = "Death knights can pick it as well" },
};

-- Legacy option ids of the retail conversion data, see Data/CustomizationNames.lua.
CE.CHOICES = {
	{ key = "skin", option = 1, label = "Skin color" },
	{ key = "face", option = 2, label = "Face" },
	{ key = "hairStyle", option = 3, label = "Hair style" },
	{ key = "hairColor", option = 4, label = "Hair color" },
	{ key = "facialHair", option = 5, label = "Facial hair" },
};

-- Which rows count as offered: everything, what a player gets, what a death knight gets.
CE.FILTERS = {
	{ value = "all", text = "Every row (NPC looks)" },
	{ value = "player", text = "Player and barber rows" },
	{ value = "dk", text = "Death knight rows" },
};

CE.CLASSES = {
	{ value = 1, text = "Any class" },
	{ value = 6, text = "Death knight" },
};

CE.state = CE.state or {
	race = 1,
	sex = 0,
	class = 1,
	filter = "all",
	section = 0,
	look = { skin = 0, face = 0, hairStyle = 0, hairColor = 0, facialHair = 0 },
	ignoreBake = true,
	hideGear = false,
};

local listeners = {};

function CE.OnChanged(func)
	table.insert(listeners, func);
end

function CE.Changed()
	for _, func in ipairs(listeners) do
		local ok, err = pcall(func);

		if ( not ok ) then
			GameEditor_Print("Customization editor: "..tostring(err), 1, 0.3, 0.3);
		end
	end
end

function CE.HasFlag(flags, bitIndex)
	return ME.HasBit(flags, bitIndex);
end

function CE.Passes(flags, filter)
	flags = Num(flags);
	local player = CE.HasFlag(flags, 0) or CE.HasFlag(flags, 1);

	if ( filter == "player" ) then
		return player and not CE.HasFlag(flags, 2) and not CE.HasFlag(flags, 3);
	elseif ( filter == "dk" ) then
		return player and (CE.HasFlag(flags, 2) or CE.HasFlag(flags, 4)) and not CE.HasFlag(flags, 3);
	end

	return true;
end

function CE.FlagTags(flags)
	local tags = {};

	for _, flag in ipairs(CE.FLAGS) do
		if ( CE.HasFlag(flags, flag.bit) ) then
			table.insert(tags, flag.name);
		end
	end

	return table.concat(tags, ", ");
end

-- Rows of a race and sex ------------------------------------------------------------------------------------

local cache = {};

local function Invalidate()
	cache = {};
end

CE.store:OnChanged(Invalidate);
CE.Invalidate = Invalidate;

-- { rows, slot[section][variation][color] = active row, hair[variation] = { geoset rows }, facial = { variation = geosets } }.
function CE.Index(race, sex)
	race, sex = Num(race), Num(sex);
	local key = race..":"..sex;

	if ( cache[key] ) then
		return cache[key];
	end

	local index = { rows = {}, slot = {}, hair = {}, facial = {} };

	for _, row in ipairs(ME.Quiet("CustomizationEditor_GetSections", race, sex) or {}) do
		table.insert(index.rows, row);

		if ( row.active ) then
			index.slot[row.section] = index.slot[row.section] or {};
			index.slot[row.section][row.variation] = index.slot[row.section][row.variation] or {};
			index.slot[row.section][row.variation][row.color] = row;
		end
	end

	table.sort(index.rows, function(a, b)
		if ( a.section ~= b.section ) then
			return a.section < b.section;
		elseif ( a.variation ~= b.variation ) then
			return a.variation < b.variation;
		elseif ( a.color ~= b.color ) then
			return a.color < b.color;
		end

		return a.id < b.id;
	end);

	for _, row in ipairs(ME.Quiet("CustomizationEditor_GetHairGeosets", race, sex) or {}) do
		index.hair[row.variation] = index.hair[row.variation] or {};
		table.insert(index.hair[row.variation], row);
	end

	for _, row in ipairs(ME.Quiet("CustomizationEditor_GetFacialHairStyles", race, sex) or {}) do
		index.facial[row.variation] = row.geosets;
	end

	cache[key] = index;
	return index;
end

function CE.Slot(index, section, variation, color)
	local bySection = index.slot[section];
	local byVariation = bySection and bySection[variation];
	return byVariation and byVariation[color];
end

local function SortedKeys(set)
	local keys = {};

	for key in pairs(set) do
		table.insert(keys, key);
	end

	table.sort(keys);
	return keys;
end

-- The values a choice can take given the rest of the look, each { value, row }.
function CE.Values(key, look, state)
	state = state or CE.state;
	look = look or state.look;
	local index = CE.Index(state.race, state.sex);
	local found = {};

	local function Add(value, row)
		if ( not row or CE.Passes(row.flags, state.filter) ) then
			found[value] = found[value] or row or false;
		end
	end

	if ( key == "skin" ) then
		for color, row in pairs((index.slot[CE.SKIN] or {})[0] or {}) do
			Add(color, row);
		end
	elseif ( key == "face" ) then
		for variation, colors in pairs(index.slot[CE.FACE] or {}) do
			if ( colors[look.skin] ) then
				Add(variation, colors[look.skin]);
			end
		end
	elseif ( key == "hairStyle" ) then
		for variation, colors in pairs(index.slot[CE.HAIR] or {}) do
			for color, row in pairs(colors) do
				if ( CE.Passes(row.flags, state.filter) ) then
					Add(variation, colors[look.hairColor] or row);
					break;
				end
			end
		end
	elseif ( key == "hairColor" ) then
		for color, row in pairs((index.slot[CE.HAIR] or {})[look.hairStyle] or {}) do
			Add(color, row);
		end
	elseif ( key == "facialHair" ) then
		local textured = index.slot[CE.FACIAL] or {};

		for variation in pairs(index.facial) do
			local row = textured[variation] and textured[variation][look.hairColor];
			Add(variation, row);
		end

		for variation, colors in pairs(textured) do
			if ( colors[look.hairColor] ) then
				Add(variation, colors[look.hairColor]);
			end
		end
	end

	local values = {};

	for _, value in ipairs(SortedKeys(found)) do
		table.insert(values, { value = value, row = found[value] or nil });
	end

	return values;
end

-- The CharSections row the choice draws from in this look, nil when it has none.
function CE.RowOf(key, look, state)
	state = state or CE.state;
	look = look or state.look;
	local index = CE.Index(state.race, state.sex);

	if ( key == "skin" ) then
		return CE.Slot(index, CE.SKIN, 0, look.skin);
	elseif ( key == "face" ) then
		return CE.Slot(index, CE.FACE, look.face, look.skin);
	elseif ( key == "hairStyle" or key == "hairColor" ) then
		return CE.Slot(index, CE.HAIR, look.hairStyle, look.hairColor);
	elseif ( key == "facialHair" ) then
		return CE.Slot(index, CE.FACIAL, look.facialHair, look.hairColor);
	end
end

local function Contains(values, value)
	for _, entry in ipairs(values) do
		if ( entry.value == value ) then
			return true;
		end
	end

	return false;
end

-- Moves choices that no longer fit the rest of the look to their first valid value, like the barber shop does.
function CE.Normalize(look, state)
	for _, choice in ipairs({ "skin", "face", "hairStyle", "hairColor", "facialHair" }) do
		local values = CE.Values(choice, look, state);

		if ( #values > 0 and not Contains(values, look[choice]) ) then
			look[choice] = values[1].value;
		end
	end

	return look;
end

-- Moves only the choices that hang on the changed one, a stored NPC look keeps everything else as it is.
local DEPENDENTS = { skin = { "face" }, hairStyle = { "hairColor" }, hairColor = { "facialHair" } };

function CE.NormalizeDependents(look, key, state)
	for _, dependent in ipairs(DEPENDENTS[key] or {}) do
		local values = CE.Values(dependent, look, state);

		if ( #values > 0 and not Contains(values, look[dependent]) ) then
			look[dependent] = values[1].value;
		end
	end

	return look;
end

-- Retail names -------------------------------------------------------------------------------------------------------

local function NamesOf(race, sex)
	local byRace = Data.CustomizationNames and Data.CustomizationNames[Num(race)];
	return byRace and byRace[Num(sex)];
end

-- The label of a choice for the race, retail calls facial hair by what it is (Piercings, Tusks, Horns...).
function CE.ChoiceLabel(choice, state)
	state = state or CE.state;
	local names = NamesOf(state.race, state.sex);
	local name = names and names.options and names.options[choice.option];
	return name and name ~= "" and name or choice.label;
end

-- name, rgb, guessed for a legacy index of a choice, from the retail export.
function CE.ChoiceName(choice, value, state)
	state = state or CE.state;
	local names = NamesOf(state.race, state.sex);
	local entry = names and names[choice.option] and names[choice.option][Num(value)];

	if ( not entry ) then
		return nil;
	end

	return entry[1] ~= "" and entry[1] or nil, entry[2], names.guessed and names.guessed[choice.option];
end

function CE.ChoiceByKey(key)
	for _, choice in ipairs(CE.CHOICES) do
		if ( choice.key == key ) then
			return choice;
		end
	end
end

-- The color code of an rgb number for a |c escape.
function CE.ColorCode(rgb)
	return format("|cff%06x", Num(rgb));
end

-- "3  Prince" with a swatch block when the retail data has one.
function CE.ValueText(choice, value, state, compact)
	local name, rgb, guessed = CE.ChoiceName(choice, value, state);
	local text = tostring(value);

	if ( rgb ) then
		text = text.."  "..CE.ColorCode(rgb).."||||||||".."|r";
	end

	if ( name ) then
		text = text.."  "..name;
	end

	if ( guessed and (name or rgb) ) then
		text = text..(compact and " |cff808080~|r" or " |cff808080(retail order guess)|r");
	end

	return text;
end

-- What a section row stands for in words, used by the row list.
function CE.RowText(row, state)
	state = state or CE.state;
	local parts = {};

	if ( row.section == CE.SKIN or row.section == CE.UNDERWEAR ) then
		table.insert(parts, "Skin "..CE.ValueText(CE.CHOICES[1], row.color, state));
	elseif ( row.section == CE.FACE ) then
		table.insert(parts, "Face "..CE.ValueText(CE.CHOICES[2], row.variation, state));
		table.insert(parts, "skin "..CE.ValueText(CE.CHOICES[1], row.color, state));
	elseif ( row.section == CE.HAIR ) then
		table.insert(parts, "Style "..CE.ValueText(CE.CHOICES[3], row.variation, state));
		table.insert(parts, "color "..CE.ValueText(CE.CHOICES[4], row.color, state));
	elseif ( row.section == CE.FACIAL ) then
		table.insert(parts, CE.ChoiceLabel(CE.CHOICES[5], state).." "..CE.ValueText(CE.CHOICES[5], row.variation, state));
		table.insert(parts, "color "..CE.ValueText(CE.CHOICES[4], row.color, state));
	end

	return table.concat(parts, ", ");
end

-- Picks the look that shows a section row in the preview.
function CE.ShowRow(row)
	local look = CE.state.look;

	if ( row.section == CE.SKIN or row.section == CE.UNDERWEAR ) then
		look.skin = row.color;
	elseif ( row.section == CE.FACE ) then
		look.face, look.skin = row.variation, row.color;
	elseif ( row.section == CE.HAIR ) then
		look.hairStyle, look.hairColor = row.variation, row.color;
	elseif ( row.section == CE.FACIAL ) then
		look.facialHair, look.hairColor = row.variation, row.color;
	end
end

-- Race and look ------------------------------------------------------------------------------------------------------

function CE.RaceItems()
	local items, seen = {}, {};

	for _, item in ipairs(GameEditor_DbcList("ChrRaces")) do
		if ( not seen[item.value] ) then
			seen[item.value] = true;
			table.insert(items, { value = item.value, text = format("%d  %s", item.value, DE.RaceName(item.value)) });
		end
	end

	return items;
end

function CE.SetRace(race, sex)
	local state = CE.state;
	state.race, state.sex = Num(race), Num(sex);
	CE.Normalize(state.look);
	CE.Changed();
end

function CE.SetChoice(key, value)
	CE.state.look[key] = Num(value);
	CE.Normalize(CE.state.look);
	CE.Changed();
end

-- Steps a choice through its valid values, wrapping at either end.
function CE.Step(key, delta)
	local values = CE.Values(key);

	if ( #values == 0 ) then
		return;
	end

	local at = 0;

	for position, entry in ipairs(values) do
		if ( entry.value == CE.state.look[key] ) then
			at = position;
			break;
		end
	end

	at = at == 0 and 1 or ((at - 1 + delta) % #values) + 1;
	CE.SetChoice(key, values[at].value);
end

function CE.Randomize()
	local look = CE.state.look;

	for _, choice in ipairs(CE.CHOICES) do
		local values = CE.Values(choice.key, look);

		if ( #values > 0 ) then
			look[choice.key] = values[random(#values)].value;
		end
	end

	CE.Normalize(look);
	CE.Changed();
end

function CE.PreviewLook()
	local state = CE.state;
	local look = state.look;
	return { race = state.race, sex = state.sex, class = state.class, skin = look.skin, face = look.face, hairStyle = look.hairStyle, hairColor = look.hairColor, facialHair = look.facialHair };
end

function CE.PreviewKey()
	local state = CE.state;
	local look = state.look;
	return table.concat({ state.race, state.sex, state.class, look.skin, look.face, look.hairStyle, look.hairColor, look.facialHair }, ":");
end

-- Units in the world -----------------------------------------------------------------------------------------------------

CE.TARGETS = {
	target = { text = "target", empty = "Target a character first" },
	selection = { text = "selection", empty = "Select a creature in the editor first" },
	player = { text = "yourself", empty = "No player" },
};

-- The unit argument the C++ side takes for target, selection or player.
function CE.UnitOf(which)
	if ( which == "selection" ) then
		local kind, guid = GameEditor_GetSelection();
		return kind == "creature" and guid or nil;
	end

	return UnitExists(which) and which or nil;
end

function CE.UnitInfo(which)
	local unit = CE.UnitOf(which);
	return unit and ME.Quiet("CustomizationEditor_GetUnit", unit), unit;
end

local function Who(info)
	return info and info.name and info.name ~= "" and info.name or "the unit";
end

function CE.ApplyTo(which)
	local info, unit = CE.UnitInfo(which);

	if ( not info ) then
		GameEditor_Notify(CE.TARGETS[which].empty, "info");
		return;
	end

	local state = CE.state;
	local look = state.look;
	local ok, err = ME.Do("CustomizationEditor_SetUnit", unit, {
		race = state.race, sex = state.sex,
		skin = look.skin, face = look.face, hairStyle = look.hairStyle, hairColor = look.hairColor, facialHair = look.facialHair,
		ignoreBake = state.ignoreBake, hideGear = state.hideGear,
	});

	if ( ok ) then
		local swapped = Num(info.nativeRace) ~= state.race or Num(info.nativeSex) ~= state.sex;
		GameEditor_Notify(format("Showing the look on %s%s%s, only this client sees it", Who(info),
			swapped and format(" as %s %s", DE.RaceName(state.race), CE.SEXES[state.sex] or "?") or "",
			state.hideGear and " without gear" or ""), "ok");
		CE.Changed();
	end

	return ok, err;
end

function CE.ReadFrom(which)
	local info = CE.UnitInfo(which);

	if ( not info ) then
		GameEditor_Notify(CE.TARGETS[which].empty, "info");
		return;
	end

	if ( not info.current ) then
		GameEditor_Notify(format("%s has no character model", Who(info)), "error");
		return;
	end

	local state = CE.state;
	state.race, state.sex = Num(info.race), Num(info.sex);
	state.class = Num(info.class) == 6 and 6 or 1;

	for _, choice in ipairs(CE.CHOICES) do
		state.look[choice.key] = Num(info.current[choice.key]);
	end

	GameEditor_Notify(format("Loaded the look of %s", Who(info)), "ok");
	CE.Changed();
end

function CE.ResetUnit(which)
	local info, unit = CE.UnitInfo(which);

	if ( not info ) then
		GameEditor_Notify(CE.TARGETS[which].empty, "info");
		return;
	end

	if ( ME.Quiet("CustomizationEditor_ClearUnit", unit) ) then
		GameEditor_Notify(format("%s shows its own look again", Who(info)), "ok");
	else
		GameEditor_Notify(format("%s has no editor look", Who(info)), "info");
	end

	CE.Changed();
end

function CE.ClearOverride(guid)
	ME.Quiet("CustomizationEditor_ClearUnit", tostring(guid));
	CE.Changed();
end

function CE.ClearAll()
	local count = Num(ME.Quiet("CustomizationEditor_ClearAll"));
	GameEditor_Notify(count > 0 and format("Dropped %d editor look%s", count, count == 1 and "" or "s") or "No unit has an editor look", count > 0 and "ok" or "info");
	CE.Changed();
end

-- Puts the look into the CreatureDisplayInfoExtra row of an NPC, unsaved in the Displays workspace.
function CE.SaveToDisplay(which)
	local info = CE.UnitInfo(which);

	if ( not info ) then
		GameEditor_Notify(CE.TARGETS[which].empty, "info");
		return;
	end

	local extraId = Num(info.extraId);

	if ( info.isPlayer or extraId <= 0 ) then
		GameEditor_Notify(format("%s has no character display row to write to, players keep their look on the server", Who(info)), "error");
		return;
	end

	if ( not DE.Open("extra", extraId) ) then
		return;
	end

	local doc = DE.store:Doc("CreatureDisplayInfoExtra", extraId);
	local look = CE.state.look;
	DE.store:SetMany(doc, { m_skinID = look.skin, m_faceID = look.face, m_hairStyleID = look.hairStyle, m_hairColorID = look.hairColor, m_facialHairID = look.facialHair });

	local bake = doc.values.m_bakeName or "";
	GameEditor_Notify(bake ~= "" and format("Set on character display %d, save it there. It still has the bake %s, clear it or the game keeps showing the baked look", extraId, bake) or format("Set on character display %d, save it there", extraId), "info");
end

function CE.Overrides()
	return ME.Quiet("CustomizationEditor_GetOverrides") or {};
end

-- Discovery ---------------------------------------------------------------------------------------------------------------

CE.FACIAL_SLOTS = { "Beard", "Moustache", "Sideburns", "Jewelry", "Eye effect" };

local discovered = {};

function CE.Discover(race, sex)
	race, sex = Num(race), Num(sex);
	local found = ME.Quiet("CustomizationEditor_Discover", race, sex);
	discovered[race..":"..sex] = found;
	return found;
end

function CE.Discovered(race, sex)
	return discovered[Num(race)..":"..Num(sex)];
end

local function TakenSlots(index, section)
	local taken = {};

	for _, row in ipairs(index.rows) do
		if ( row.section == section ) then
			taken[row.variation..":"..row.color] = true;
		end
	end

	return taken;
end

local function UsedHairGeosets(index)
	local used = {};

	for _, rows in pairs(index.hair) do
		for _, row in ipairs(rows) do
			used[Num(row.geoset) > 0 and Num(row.geoset) or 1] = true;
		end
	end

	return used;
end

-- What discovery found for a section that still has no row, as list items with a candidate kind.
function CE.Candidates(race, sex, section)
	local found = CE.Discovered(race, sex);
	local items = {};

	if ( not found ) then
		return items;
	end

	local index = CE.Index(race, sex);
	local taken = TakenSlots(index, section);

	for _, entry in ipairs(found.sections or {}) do
		if ( entry.section == section and not taken[entry.variation..":"..entry.color] ) then
			table.insert(items, { candidate = "row", id = 0, section = entry.section, variation = entry.variation, color = entry.color, textures = entry.textures, found = entry.found, guessed = entry.guessed });
		end
	end

	if ( section == CE.HAIR ) then
		local used = UsedHairGeosets(index);

		for _, entry in ipairs(found.hair or {}) do
			if ( not used[entry.geoset] ) then
				table.insert(items, { candidate = "hair", id = 0, geoset = entry.geoset });
			end
		end
	elseif ( section == CE.FACIAL ) then
		for _, entry in ipairs(found.facial or {}) do
			table.insert(items, { candidate = "facial", id = 0, slot = entry.slot, value = entry.value, geoset = entry.geoset });
		end
	end

	return items;
end

function CE.CandidateText(item)
	if ( item.candidate == "row" ) then
		return format("|cff60d060+|r %s  |cff808080not in DBC, %d of 3 textures%s|r", CE.RowText(item), Num(item.found), item.guessed and ", stock names guessed" or "");
	elseif ( item.candidate == "hair" ) then
		return format("|cff60d060+|r Hair geoset %d  |cff808080in the model, no hair style uses it|r", item.geoset);
	end

	return format("|cff808080%s geoset %d (value %d) is in the model, no facial hair style uses it|r", CE.FACIAL_SLOTS[item.slot] or "?", item.geoset, item.value);
end

local function SectionFlags(index, section)
	for _, row in ipairs(index.rows) do
		if ( row.section == section ) then
			return Num(row.flags);
		end
	end

	return 1;
end

local function CreateSectionRow(race, sex, item, flags)
	local values = { m_raceID = race, m_sexID = sex, m_baseSection = item.section, m_variationIndex = item.variation, m_colorIndex = item.color, m_flags = flags };

	for slot = 0, 2 do
		values["m_textureName["..slot.."]"] = item.textures and item.textures[slot + 1] or "";
	end

	return CE.store:Create("CharSections", values);
end

-- Makes unsaved CharSections rows for row candidates, returns the first new row.
function CE.AddCandidates(race, sex, items)
	local index = CE.Index(race, sex);
	local first;
	local count = 0;

	for _, item in ipairs(items) do
		if ( item.candidate == "row" ) then
			local created = CreateSectionRow(race, sex, item, SectionFlags(index, item.section));
			first = first or created;
			count = count + 1;
		end
	end

	return first, count;
end

-- A new hair style showing the geoset, with the textures of every color of the most complete style.
function CE.AddHairStyle(race, sex, geoset)
	local index = CE.Index(race, sex);
	local used, byStyle = {}, {};

	for _, row in ipairs(index.rows) do
		if ( row.section == CE.HAIR ) then
			used[row.variation] = true;
			byStyle[row.variation] = byStyle[row.variation] or {};
			table.insert(byStyle[row.variation], row);
		end
	end

	for variation in pairs(index.hair) do
		used[variation] = true;
	end

	local variation = 0;

	while ( used[variation] ) do
		variation = variation + 1;
	end

	local reference;

	for style, rows in pairs(byStyle) do
		if ( not reference or #rows > #byStyle[reference] or (#rows == #byStyle[reference] and style < reference) ) then
			reference = style;
		end
	end

	CE.store:Create("CharHairGeosets", { m_raceID = race, m_sexID = sex, m_variationID = variation, m_geosetID = geoset, m_showscalp = 0 });
	local first;

	for _, row in ipairs(reference and byStyle[reference] or {}) do
		local item = { section = CE.HAIR, variation = variation, color = row.color, textures = row.textures };
		local created = CreateSectionRow(race, sex, item, Num(row.flags));
		first = first or created;
	end

	return variation, first;
end

-- Pickers and form rows -----------------------------------------------------------------------------------------------------

-- Picker items of every value a choice can take, with retail names and the row each draws from.
function CE.ChoiceItems(choice, look, state)
	local items = {};

	for _, entry in ipairs(CE.Values(choice.key, look, state)) do
		local text = CE.ValueText(choice, entry.value, state);

		if ( entry.row ) then
			local tags = CE.FlagTags(entry.row.flags);
			text = text..format("  |cff808080row %d%s|r", entry.row.id, tags ~= "" and ", "..tags or "");
		end

		table.insert(items, { value = entry.value, text = text });
	end

	return items;
end

-- Where the value sits among the valid ones, as hint text.
function CE.PositionText(choice, look, state)
	local values = CE.Values(choice.key, look, state);
	local value = look[choice.key];

	if ( #values == 0 ) then
		return "|cff808080none for this race|r", values;
	end

	for position, entry in ipairs(values) do
		if ( entry.value == value ) then
			return format("|cff808080%d of %d|r", position, #values), values;
		end
	end

	return "|cffff6060no row, the client picks another|r", values;
end

-- CreatureDisplayInfoExtra look columns and the choice each one is.
CE.LOOK_COLUMNS = { m_skinID = "skin", m_faceID = "face", m_hairStyleID = "hairStyle", m_hairColorID = "hairColor", m_facialHairID = "facialHair" };

local function ExtraState(data)
	return { race = Num(data and data.m_displayRaceID), sex = Num(data and data.m_displaySexID), class = 1, filter = "all" };
end

local function ExtraLook(data)
	local look = {};

	for column, key in pairs(CE.LOOK_COLUMNS) do
		look[key] = Num(data and data[column]);
	end

	return look;
end

-- Sets one choice of a character display form and moves the choices that hang on it, all in one edit.
local function SetExtraLook(form, key, value)
	local data = form.data;

	if ( not data or not form.onSet ) then
		return;
	end

	local look = ExtraLook(data);
	look[key] = Num(value);
	CE.NormalizeDependents(look, key, ExtraState(data));

	local fields = {};

	for column, lookKey in pairs(CE.LOOK_COLUMNS) do
		if ( look[lookKey] ~= Num(data[column]) ) then
			fields[column] = look[lookKey];
		end
	end

	if ( next(fields) ) then
		form.onSet(fields);
	end
end

local function StepExtraLook(form, key, delta)
	local data = form.data;

	if ( not data ) then
		return;
	end

	local look = ExtraLook(data);
	local values = CE.Values(key, look, ExtraState(data));

	if ( #values == 0 ) then
		return;
	end

	local at = 0;

	for position, entry in ipairs(values) do
		if ( entry.value == look[key] ) then
			at = position;
			break;
		end
	end

	at = at == 0 and 1 or ((at - 1 + delta) % #values) + 1;
	SetExtraLook(form, key, values[at].value);
end

-- A look column of a CreatureDisplayInfoExtra form: the index, stepping through the valid values of the race, a named picker and the CharSections row.
function CE.LookFormRow(form, column, label, tooltip)
	local key = CE.LOOK_COLUMNS[column];
	local choice = CE.ChoiceByKey(key);
	local item = form:Number(column, label, 0, 255, 1, 0, tooltip);
	local labelText = item.frame:GetRegions();
	item.height = 42;

	local prev = Common.Button(item.frame, "<", 22, function() StepExtraLook(form, key, -1); end, "Previous value this race and sex has");
	prev:SetPoint("LEFT", item.spin, "RIGHT", 4, 0);
	local nextButton = Common.Button(item.frame, ">", 22, function() StepExtraLook(form, key, 1); end, "Next value this race and sex has");
	nextButton:SetPoint("LEFT", prev, "RIGHT", 2, 0);
	local pick = Common.Button(item.frame, "...", 26, function()
		local data = form.data;

		if ( data ) then
			local state = ExtraState(data);
			GameEditor_PickValue(CE.ChoiceLabel(choice, state), CE.ChoiceItems(choice, ExtraLook(data), state), Num(data[column]), function(value)
				SetExtraLook(form, key, value);
			end, nil, { anyNumber = true });
		end
	end, "Pick from every value with its retail name");
	pick:SetPoint("LEFT", nextButton, "RIGHT", 4, 0);
	local go = Common.Button(item.frame, "Row", 40, function()
		local data = form.data;
		local row = data and CE.RowOf(key, ExtraLook(data), ExtraState(data));

		if ( row and CE.OpenRow ) then
			CE.OpenRow(row.id);
		else
			GameEditor_Notify("This value has no CharSections row", "info");
		end
	end, "Edit the CharSections row this value draws in the Customizations workspace");
	go:SetPoint("LEFT", pick, "RIGHT", 4, 0);

	item.hint:ClearAllPoints();
	item.hint:SetPoint("TOPLEFT", item.frame, "TOPLEFT", ME.LABEL_WIDTH, -24);
	item.hint:SetPoint("RIGHT", item.frame, "RIGHT", 0, 0);
	item.hintFunc = function(value, data)
		local state = ExtraState(data);
		local look = ExtraLook(data);
		local position = CE.PositionText(choice, look, state);
		return CE.ValueText(choice, value, state, true).."  "..position;
	end;

	local refresh = item.refresh;
	item.refresh = function(data, info)
		refresh(data, info);
		local values = data and CE.Values(key, ExtraLook(data), ExtraState(data)) or {};

		if ( labelText and labelText.SetText ) then
			labelText:SetText(data and CE.ChoiceLabel(choice, ExtraState(data)) or label);
		end

		ME.SetEnabled(prev, #values > 1);
		ME.SetEnabled(nextButton, #values > 1);
		ME.SetEnabled(pick, data ~= nil);
		ME.SetEnabled(go, data ~= nil and CE.RowOf(key, ExtraLook(data), ExtraState(data)) ~= nil);
	end;

	return item;
end
