-- Customizations workspace: a look tool that previews and shows choice combinations on units in the world, and a CharSections row editor.

local CE = GameEditorCustomization;
local ME = GameEditorModel;
local DE = GameEditorDisplay;
local Common = GameEditorObject;

local Num = CE.Num;
local store = CE.store;
local state = CE.state;

local FORM_WIDTH = 470;
local LOOK_PREVIEW_HEIGHT = 260;
local ROWS_PREVIEW_HEIGHT = 190;
local ROW_LIST_HEIGHT = 170;

local panels = {};

local function RefreshPanels()
	for _, panel in pairs(panels) do
		if ( panel:IsShown() ) then
			panel:Refresh();
		end
	end
end

CE.OnChanged(RefreshPanels);

store:OnChanged(function()
	for _, panel in pairs(panels) do
		panel.preview:Invalidate();
	end

	RefreshPanels();

	if ( DE.RefreshPanels ) then
		DE.RefreshPanels(true);
	end
end);

local function SelectValue(combo, value)
	for index, item in ipairs(combo.items) do
		if ( item.value == value ) then
			NoggitComboBox_SetSelected(combo, index, true);
			return;
		end
	end

	combo.text:SetText(tostring(value));
end

local function DirtyCount()
	return #store:Dirty();
end

local function Save()
	if ( DirtyCount() == 0 ) then
		GameEditor_Notify("Nothing to save", "info");
		return;
	end

	store:SaveAll();
end

local function Revert()
	local fresh = {};

	for _, doc in ipairs(store:Dirty()) do
		if ( doc.isNew ) then
			table.insert(fresh, doc);
		end
	end

	store:ConfirmRevert(function()
		-- A reverted new row stays in the client, race 0 takes it off every character.
		for _, doc in ipairs(fresh) do
			ME.Quiet("DbcEditor_ApplyLocal", doc.tableName, doc.id, { m_raceID = 0 });
		end

		if ( #fresh > 0 ) then
			store:Changed();
		end

		GameEditor_Notify("Reverted the unsaved CharSections and hair geoset rows", "ok");
	end);
end

-- Shared header ---------------------------------------------------------------------------------------------------

local function BuildHeader(panel)
	local first = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationHeader"), panel);
	first:SetHeight(22);
	first:SetPoint("TOPLEFT", panel, "TOPLEFT", 6, -6);
	first:SetPoint("TOPRIGHT", panel, "TOPRIGHT", -6, -6);

	panel.race = NoggitComboBox_Create(first, 190, CE.RaceItems(), 1, function(_, _, item)
		CE.SetRace(item.value, state.sex);
	end);
	panel.race:SetPoint("LEFT", first, "LEFT", 0, 0);

	panel.sex = NoggitComboBox_Create(first, 84, { { value = 0, text = "Male" }, { value = 1, text = "Female" } }, 1, function(_, _, item)
		CE.SetRace(state.race, item.value);
	end);
	panel.sex:SetPoint("LEFT", panel.race, "RIGHT", 4, 0);

	panel.class = NoggitComboBox_Create(first, 112, CE.CLASSES, 1, function(_, _, item)
		state.class = item.value;
		CE.Changed();
	end);
	panel.class:SetPoint("LEFT", panel.sex, "RIGHT", 4, 0);
	Common.Tooltip(panel.class, "Death knights get the eye glow geoset and their own rows");

	local second = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationHeader"), panel);
	second:SetHeight(22);
	second:SetPoint("TOPLEFT", first, "BOTTOMLEFT", 0, -4);
	second:SetPoint("TOPRIGHT", first, "BOTTOMRIGHT", 0, -4);

	panel.filter = NoggitComboBox_Create(second, 190, CE.FILTERS, 1, function(_, _, item)
		state.filter = item.value;
		CE.Normalize(state.look);
		CE.Changed();
	end);
	panel.filter:SetPoint("LEFT", second, "LEFT", 0, 0);
	Common.Tooltip(panel.filter, "Which rows the choices step through, by their flags");

	local fromTarget = Common.Button(second, "From target", 90, function() CE.ReadFrom("target"); end, "Load the race, sex and look of your target");
	fromTarget:SetPoint("LEFT", panel.filter, "RIGHT", 4, 0);
	local random = Common.Button(second, "Random", 64, CE.Randomize, "Pick a random valid value for every choice");
	random:SetPoint("LEFT", fromTarget, "RIGHT", 4, 0);

	panel.RefreshHeader = function()
		panel.race.items = CE.RaceItems();
		SelectValue(panel.race, state.race);
		SelectValue(panel.sex, state.sex);
		SelectValue(panel.class, state.class);
		SelectValue(panel.filter, state.filter);
	end;

	return second;
end

local function BuildPreview(panel, anchor, height)
	local holder = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationPreviewHolder"), panel);
	holder:SetHeight(height);
	holder:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", 0, -6);
	holder:SetPoint("RIGHT", panel, "RIGHT", -6, 0);
	panel.preview = DE.CreatePreview(holder);
	return holder;
end

local function ShowPreview(panel)
	panel.preview:ShowLook(CE.PreviewLook(), CE.PreviewKey());
end

local function BuildBar(panel)
	local bar = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationBar"), panel);
	bar:SetHeight(24);
	bar:SetPoint("BOTTOMLEFT", panel, "BOTTOMLEFT", 6, 6);
	bar:SetPoint("BOTTOMRIGHT", panel, "BOTTOMRIGHT", -6, 6);

	panel.save = Common.Button(bar, "Save", 70, Save, "Send every changed CharSections and hair geoset row to the server (Ctrl+S)");
	panel.save:SetPoint("RIGHT", bar, "RIGHT", 0, 0);
	panel.revert = Common.Button(bar, "Revert", 60, Revert, "Throw away the unsaved row changes");
	panel.revert:SetPoint("RIGHT", panel.save, "LEFT", -4, 0);
	panel.status = Common.Label(bar, "", nil, NOGGIT_COLOR_DISABLED);
	panel.status:SetPoint("LEFT", bar, "LEFT", 2, 0);
	panel.status:SetPoint("RIGHT", panel.revert, "LEFT", -4, 0);

	panel.RefreshBar = function(text)
		local dirty = DirtyCount();
		ME.SetEnabled(panel.save, dirty > 0);
		ME.SetEnabled(panel.revert, dirty > 0);

		if ( dirty > 0 ) then
			panel.status:SetText(format("%d unsaved row%s", dirty, dirty == 1 and "" or "s"));
			NoggitText_SetColor(panel.status, NOGGIT_COLOR_GOLD);
		else
			panel.status:SetText(text or "");
			NoggitText_SetColor(panel.status, NOGGIT_COLOR_DISABLED);
		end
	end;

	return bar;
end

-- Opens a row in the row editor.
function CE.OpenRow(id)
	local doc = store:Doc("CharSections", id);

	if ( not doc ) then
		GameEditor_Notify(format("CharSections %s does not exist", tostring(id)), "error");
		return false;
	end

	local values = doc.values;
	state.race, state.sex = Num(values.m_raceID), Num(values.m_sexID);
	state.section = Num(values.m_baseSection);
	state.rowId = doc.id;
	CE.ShowRow({ section = state.section, variation = Num(values.m_variationIndex), color = Num(values.m_colorIndex) });

	if ( GameEditor_GetWorkspace() ~= "customization" or GameEditor_GetActiveTool() ~= "sections" ) then
		GameEditor_SetWorkspace("customization", "sections");
	end

	CE.Changed();
	return true;
end

-- Looks tool ------------------------------------------------------------------------------------------------------------

local function BuildChoiceRow(parent, choice, anchor)
	local row = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationChoice"), parent);
	row:SetHeight(24);
	row:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", 0, -2);
	row:SetPoint("TOPRIGHT", anchor, "BOTTOMRIGHT", 0, -2);

	row.label = Common.Label(row, choice.label);
	row.label:SetPoint("LEFT", row, "LEFT", 0, 0);
	row.label:SetWidth(110);

	local prev = Common.Button(row, "<", 24, function() CE.Step(choice.key, -1); end, "Previous value");
	prev:SetPoint("LEFT", row, "LEFT", 112, 0);
	local nextButton = Common.Button(row, ">", 24, function() CE.Step(choice.key, 1); end, "Next value");
	nextButton:SetPoint("LEFT", prev, "RIGHT", 2, 0);

	local edit = Common.Button(row, "Row", 44, function()
		local section = CE.RowOf(choice.key);

		if ( section ) then
			CE.OpenRow(section.id);
		else
			GameEditor_Notify("This value has no CharSections row, New row in the row editor makes one", "info");
		end
	end, "Edit the CharSections row this value draws");
	edit:SetPoint("RIGHT", row, "RIGHT", 0, 0);

	local pick = Common.Button(row, "...", 26, function()
		GameEditor_PickValue(CE.ChoiceLabel(choice), CE.ChoiceItems(choice), state.look[choice.key], function(value)
			CE.SetChoice(choice.key, value);
		end, nil, { anyNumber = true });
	end, "Pick from every value with its retail name");
	pick:SetPoint("RIGHT", edit, "LEFT", -4, 0);

	row.value = Common.Label(row, "", nil, NOGGIT_COLOR_TEXT);
	row.value:SetPoint("LEFT", nextButton, "RIGHT", 8, 0);
	row.value:SetPoint("RIGHT", pick, "LEFT", -6, 0);

	row.Refresh = function()
		local values = CE.Values(choice.key);
		local value = state.look[choice.key];
		local at;

		for position, entry in ipairs(values) do
			if ( entry.value == value ) then
				at = position;
				break;
			end
		end

		row.label:SetText(CE.ChoiceLabel(choice));
		local text = CE.ValueText(choice, value);

		if ( #values == 0 ) then
			text = text.."  |cff808080none for this race|r";
		elseif ( not at ) then
			text = text.."  |cffff6060not offered, the client picks another|r";
		else
			text = text..format("  |cff808080%d of %d|r", at, #values);
		end

		row.value:SetText(text);
		ME.SetEnabled(prev, #values > 1);
		ME.SetEnabled(nextButton, #values > 1);
		ME.SetEnabled(edit, CE.RowOf(choice.key) ~= nil);
	end;

	return row;
end

local function OverrideText(info)
	if ( info.missing ) then
		return format("|cff808080unit %s, not in view|r", info.guid);
	end

	return format("%s  |cff808080%s %s%s|r", info.name ~= "" and info.name or "unit", DE.RaceName(info.race), CE.SEXES[Num(info.sex)] or "?", info.hideGear and ", no gear" or "");
end

local function BuildLooks(parent)
	local panel = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationLooks"), parent);
	local header = BuildHeader(panel);
	local holder = BuildPreview(panel, header, LOOK_PREVIEW_HEIGHT);

	local rows = {};
	local anchor = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationAnchor"), panel);
	anchor:SetHeight(1);
	anchor:SetPoint("TOPLEFT", holder, "BOTTOMLEFT", 0, -4);
	anchor:SetPoint("TOPRIGHT", holder, "BOTTOMRIGHT", 0, -4);

	for _, choice in ipairs(CE.CHOICES) do
		local row = BuildChoiceRow(panel, choice, anchor);
		table.insert(rows, row);
		anchor = row;
	end

	local worldTitle = Common.Label(panel, "In the world", "NoggitFontBold", NOGGIT_COLOR_GOLD);
	worldTitle:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", 0, -12);
	local worldNote = Common.Label(panel, "Only this client sees it, nothing reaches the server", nil, NOGGIT_COLOR_DISABLED);
	worldNote:SetPoint("LEFT", worldTitle, "RIGHT", 8, 0);

	local showRow = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationWorld"), panel);
	showRow:SetHeight(22);
	showRow:SetPoint("TOPLEFT", worldTitle, "BOTTOMLEFT", 0, -6);
	showRow:SetPoint("RIGHT", panel, "RIGHT", -6, 0);

	local onTarget = Common.Button(showRow, "Show on target", 106, function() CE.ApplyTo("target"); end, "Draw your target with this look");
	onTarget:SetPoint("LEFT", showRow, "LEFT", 0, 0);
	local onSelection = Common.Button(showRow, "On selection", 92, function() CE.ApplyTo("selection"); end, "Draw the creature selected in the editor with this look");
	onSelection:SetPoint("LEFT", onTarget, "RIGHT", 4, 0);
	local onMe = Common.Button(showRow, "On me", 60, function() CE.ApplyTo("player"); end, "Draw your own character with this look");
	onMe:SetPoint("LEFT", onSelection, "RIGHT", 4, 0);
	local ignoreBake = NoggitCheckBox_Create(showRow, "Ignore NPC bake", state.ignoreBake, function(_, checked)
		state.ignoreBake = checked and true or false;
	end);
	ignoreBake:SetPoint("LEFT", onMe, "RIGHT", 8, 0);
	Common.Tooltip(ignoreBake, "NPCs with a baked texture ignore skin, face and hair textures, this builds the texture from the choices instead");
	local hideGear = NoggitCheckBox_Create(showRow, "Hide gear", state.hideGear, function(_, checked)
		state.hideGear = checked and true or false;
	end);
	hideGear:SetPoint("LEFT", ignoreBake, "RIGHT", 8, 0);
	Common.Tooltip(hideGear, "Draw the unit without armor, weapons or a bake so only the customizations show. Takes effect the next time you show the look");

	local unitRow = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationWorld"), panel);
	unitRow:SetHeight(22);
	unitRow:SetPoint("TOPLEFT", showRow, "BOTTOMLEFT", 0, -4);
	unitRow:SetPoint("TOPRIGHT", showRow, "BOTTOMRIGHT", 0, -4);

	local reset = Common.Button(unitRow, "Reset target", 92, function() CE.ResetUnit("target"); end, "Your target shows its own look again");
	reset:SetPoint("LEFT", unitRow, "LEFT", 0, 0);
	local toDisplay = Common.Button(unitRow, "Write to character display", 170, function() CE.SaveToDisplay("target"); end, "Put this look into the CreatureDisplayInfoExtra row of the targeted NPC, it opens unsaved in Displays");
	toDisplay:SetPoint("LEFT", reset, "RIGHT", 4, 0);
	local clearAll = Common.Button(unitRow, "Clear all", 70, CE.ClearAll, "Every unit shows its own look again");
	clearAll:SetPoint("RIGHT", unitRow, "RIGHT", 0, 0);

	panel.targetLine = Common.Label(panel, "", nil, NOGGIT_COLOR_DISABLED);
	panel.targetLine:SetPoint("TOPLEFT", unitRow, "BOTTOMLEFT", 0, -6);
	panel.targetLine:SetPoint("RIGHT", panel, "RIGHT", -6, 0);

	local bar = BuildBar(panel);

	panel.overrides = NoggitListBox_Create(panel, 20, function(row)
		row.name = NoggitUI_FontString(row, "");
		row.name:SetPoint("LEFT", row, "LEFT", 6, 0);
		row.name:SetPoint("RIGHT", row, "RIGHT", -70, 0);
		row.clear = Common.Button(row, "Reset", 56, function()
			if ( row.info ) then
				CE.ClearOverride(row.info.guid);
			end
		end, "This unit shows its own look again");
		row.clear:SetHeight(18);
		row.clear:SetPoint("RIGHT", row, "RIGHT", -4, 0);
	end, function(row, item)
		row.info = item;
		row.name:SetText(OverrideText(item));
	end);
	panel.overrides:SetPoint("TOPLEFT", panel.targetLine, "BOTTOMLEFT", -2, -6);
	panel.overrides:SetPoint("BOTTOMRIGHT", bar, "TOPRIGHT", 0, 6);
	panel.overrides.onDoubleClick = function(item)
		if ( item and not item.missing and item.override ) then
			state.race, state.sex = Num(item.race), Num(item.sex);

			for _, choice in ipairs(CE.CHOICES) do
				state.look[choice.key] = Num(item.current and item.current[choice.key]);
			end

			CE.Changed();
		end
	end;
	Common.Tooltip(panel.overrides, "Units showing an editor look, double click loads one");

	panel.Refresh = function(self)
		if ( not self:IsShown() ) then
			return;
		end

		self:RefreshHeader();
		CE.Index(state.race, state.sex);

		for _, row in ipairs(rows) do
			row:Refresh();
		end

		ShowPreview(self);

		local info = CE.UnitInfo("target");

		if ( info and info.current ) then
			local look = info.current;
			self.targetLine:SetText(format("Target: %s, %s %s, skin %d face %d hair %d/%d facial %d%s%s", info.name ~= "" and info.name or "unit", DE.RaceName(info.race), CE.SEXES[Num(info.sex)] or "?", look.skin, look.face, look.hairStyle, look.hairColor, look.facialHair, info.baked and ", baked" or "", info.overridden and ", |cffffcc00editor look|r" or ""));
		elseif ( info ) then
			self.targetLine:SetText(format("Target: %s has no character model", info.name ~= "" and info.name or "unit"));
		else
			self.targetLine:SetText("No target");
		end

		NoggitListBox_SetItems(self.overrides, CE.Overrides(), true);
		self.RefreshBar(format("%s %s", DE.RaceName(state.race), CE.SEXES[state.sex] or "?"));
	end;

	local elapsedSince = 0;

	panel:SetScript("OnUpdate", function(self, elapsed)
		elapsedSince = elapsedSince + elapsed;

		if ( elapsedSince > 1 ) then
			elapsedSince = 0;
			NoggitListBox_SetItems(self.overrides, CE.Overrides(), true);
		end
	end);
	panel:SetScript("OnShow", function(self) self:Refresh(); end);
	panel:RegisterEvent("PLAYER_TARGET_CHANGED");
	panel:RegisterEvent("UNIT_MODEL_CHANGED");
	panel:SetScript("OnEvent", function(self, event, unit)
		if ( event == "PLAYER_TARGET_CHANGED" or unit == "target" or unit == "player" ) then
			self:Refresh();
		end
	end);

	panels.looks = panel;
	return panel;
end

-- CharSections rows tool --------------------------------------------------------------------------------------------

local function SectionRows()
	local rows = {};

	for _, row in ipairs(CE.Index(state.race, state.sex).rows) do
		if ( row.section == state.section ) then
			table.insert(rows, row);
		end
	end

	return rows;
end

local function SelectedDoc()
	local doc = state.rowId and store:Doc("CharSections", state.rowId);

	if ( doc and Num(doc.values.m_raceID) == state.race and Num(doc.values.m_sexID) == state.sex and Num(doc.values.m_baseSection) == state.section ) then
		return doc;
	end
end

-- The hair geoset row of a hair style, the first when there are several.
local function HairGeosetDoc(variation)
	local rows = CE.Index(state.race, state.sex).hair[variation];
	return rows and rows[1] and store:Doc("CharHairGeosets", rows[1].id);
end

local function FreeIndex(field, fixed)
	local used = {};

	for _, row in ipairs(SectionRows()) do
		if ( not fixed or fixed(row) ) then
			used[row[field]] = true;
		end
	end

	local index = 0;

	while ( used[index] ) do
		index = index + 1;
	end

	return index;
end

-- A copy of the selected row with the next free color (same variation) or the next free variation.
local function NewRow(kind)
	local doc = SelectedDoc();
	local values;

	if ( doc ) then
		values = {};

		for key, value in pairs(doc.values) do
			values[key] = value;
		end
	else
		values = { m_raceID = state.race, m_sexID = state.sex, m_baseSection = state.section, m_flags = 1, m_variationIndex = 0, m_colorIndex = 0 };
	end

	if ( kind == "variation" ) then
		values.m_variationIndex = FreeIndex("variation");
	else
		local variation = Num(values.m_variationIndex);
		values.m_colorIndex = FreeIndex("color", function(row) return row.variation == variation; end);
	end

	local created = store:Create("CharSections", values);
	state.rowId = created.id;
	CE.ShowRow({ section = state.section, variation = Num(values.m_variationIndex), color = Num(values.m_colorIndex) });
	GameEditor_Notify(format("CharSections %d made, it is not on the server until you save", created.id), "info");
	CE.Changed();
end

local function NewHairGeoset()
	local doc = SelectedDoc();

	if ( not doc ) then
		return;
	end

	local variation = Num(doc.values.m_variationIndex);
	local created = store:Create("CharHairGeosets", { m_raceID = state.race, m_sexID = state.sex, m_variationID = variation, m_geosetID = 0, m_showscalp = 0 });
	GameEditor_Notify(format("CharHairGeosets %d made for hair style %d, it is not on the server until you save", created.id, variation), "info");
	CE.Changed();
end

local function Discover()
	local found = CE.Discover(state.race, state.sex);

	if ( not found ) then
		GameEditor_Notify("Discovery failed", "error");
		return;
	end

	local rows, hair, facial = 0, 0, 0;

	for _, section in ipairs(CE.TABS) do
		for _, item in ipairs(CE.Candidates(state.race, state.sex, section)) do
			if ( item.candidate == "row" ) then
				rows = rows + 1;
			elseif ( item.candidate == "hair" ) then
				hair = hair + 1;
			else
				facial = facial + 1;
			end
		end
	end

	local text = format("%s %s: %d texture set%s with no row, %d unused hair geoset%s, %d unused facial geoset%s", DE.RaceName(state.race), CE.SEXES[state.sex] or "?",
		rows, rows == 1 and "" or "s", hair, hair == 1 and "" or "s", facial, facial == 1 and "" or "s");

	if ( not found.skinRead ) then
		text = text..format(", could not read the geosets of %s", found.model ~= "" and found.model or "the race model");
	end

	GameEditor_Notify(text, (rows + hair + facial) > 0 and "ok" or "info");
	CE.Changed();
end

local function SelectCreated(doc, section, variation, color)
	if ( doc ) then
		state.rowId = doc.id;
		CE.ShowRow({ section = section, variation = variation, color = color });
	end

	CE.Changed();
end

local function AddCandidate(item)
	if ( item.candidate == "row" ) then
		local doc = CE.AddCandidates(state.race, state.sex, { item });
		GameEditor_Notify(format("CharSections %d made from the files on disk, it is not on the server until you save", doc.id), "info");
		SelectCreated(doc, item.section, item.variation, item.color);
	elseif ( item.candidate == "hair" ) then
		local variation, doc = CE.AddHairStyle(state.race, state.sex, item.geoset);
		GameEditor_Notify(format("Hair style %d made for geoset %d with every color of the fullest style, nothing is on the server until you save", variation, item.geoset), "info");
		SelectCreated(doc, CE.HAIR, variation, doc and Num(doc.values.m_colorIndex) or 0);
	else
		GameEditor_Notify(format("CharacterFacialHairStyles is read only here, add a row with %s %d on the server to use geoset %d", CE.FACIAL_SLOTS[item.slot] or "?", item.value, item.geoset), "info");
	end
end

local function AddAllFound()
	local doc, count = CE.AddCandidates(state.race, state.sex, CE.Candidates(state.race, state.sex, state.section));

	if ( count == 0 ) then
		GameEditor_Notify("Nothing found for this section, press Discover first", "info");
		return;
	end

	GameEditor_Notify(format("Made %d %s row%s from the files on disk, nothing is on the server until you save", count, string.lower(CE.SECTIONS[state.section] or ""), count == 1 and "" or "s"), "info");
	SelectCreated(doc, state.section, Num(doc.values.m_variationIndex), Num(doc.values.m_colorIndex));
end

local FACIAL_GEOSETS = { "Beard (group 1)", "Moustache (group 3)", "Sideburns (group 2)", "Jewelry (group 16)", "Eye effect (group 17)" };

local function BuildRowForm(page)
	local form = ME.CreateForm(page.child, FORM_WIDTH, function(fields)
		local doc = SelectedDoc();

		if ( not doc ) then
			return;
		end

		local rowFields, geoFields = {}, {};

		for key, value in pairs(fields) do
			local geoKey = string.match(key, "^geo_(.+)$");

			if ( geoKey ) then
				geoFields[geoKey] = value;
			else
				rowFields[key] = value;
			end
		end

		if ( next(rowFields) ) then
			store:SetMany(doc, rowFields);
		end

		local geoDoc = next(geoFields) and HairGeosetDoc(Num(doc.values.m_variationIndex));

		if ( geoDoc ) then
			store:SetMany(geoDoc, geoFields);
		end
	end);

	form:Header("CharSections");
	form:Note(function(data)
		if ( not data ) then
			return "";
		end

		local text = CE.RowText({ section = Num(data.m_baseSection), variation = Num(data.m_variationIndex), color = Num(data.m_colorIndex) });

		if ( data.hiddenBy ) then
			text = text.."  |cffff6060hidden, row "..data.hiddenBy.." has the same slot|r";
		end

		return text;
	end, 34);

	local function AxisInt(key, axis)
		local item = form:Int(key, "", 0, 255, axis == 1 and "Variation index of the row" or "Color index of the row");
		item.hintFunc = function(value, data)
			local section = Num(data.m_baseSection);
			local choice = (axis == 1) and ({ [1] = CE.CHOICES[2], [2] = CE.CHOICES[5], [3] = CE.CHOICES[3] })[section] or ((section == 2 or section == 3) and CE.CHOICES[4] or CE.CHOICES[1]);

			if ( axis == 1 and (section == 0 or section == 4) ) then
				return "keep at 0";
			end

			local name, rgb = CE.ChoiceName(choice, value);
			return (rgb and CE.ColorCode(rgb).."||||||||".."|r " or "")..(name or "");
		end;
		item.labelFor = function(data)
			return CE.AXES[Num(data and data.m_baseSection)] and CE.AXES[Num(data.m_baseSection)][axis] or "";
		end;
		return item;
	end

	local variation = AxisInt("m_variationIndex", 1);
	local color = AxisInt("m_colorIndex", 2);
	local textures = {};

	for slot = 0, 2 do
		textures[slot] = form:Path("m_textureName["..slot.."]", "Texture "..(slot + 1), "BLP path, empty for none");
	end

	form:Flags("m_flags", "Flags", CE.FLAGS, 5, "Who is offered the row, the editor look ignores them");
	form:Ref("m_raceID", "Race", "dbc:ChrRaces", "Moves the row to another race");
	form:Combo("m_sexID", "Sex", { { value = 0, text = "0  Male" }, { value = 1, text = "1  Female" } });
	local sectionItems = {};

	for _, section in ipairs(CE.TABS) do
		table.insert(sectionItems, { value = section, text = format("%d  %s", section, CE.SECTIONS[section]) });
	end

	form:Combo("m_baseSection", "Section", sectionItems);

	local hairHeader = form:Header("Hair geoset (CharHairGeosets)");
	hairHeader.visible = function(data) return data and Num(data.m_baseSection) == CE.HAIR; end;
	local hairNote = form:Note(function(data)
		if ( not data or not data.geoId ) then
			return "No hair geoset row for this style, the client shows geoset 1 of group 0. Add one below.";
		end

		return format("CharHairGeosets %d, shared by every color of hair style %d", data.geoId, Num(data.m_variationIndex));
	end, 20);
	hairNote.visible = hairHeader.visible;
	local geoset = form:Int("geo_m_geosetID", "Geoset", 0, 99, "Mesh of geoset group 0 (hair) the style shows");
	geoset.visible = function(data) return data and data.geoId ~= nil; end;
	local scalp = form:Combo("geo_m_showscalp", "Show scalp", { { value = 0, text = "0  No" }, { value = 1, text = "1  Yes, bald style" } });
	scalp.visible = geoset.visible;
	local addGeo = form:Item(26);
	addGeo.visible = function(data) return data and Num(data.m_baseSection) == CE.HAIR and not data.geoId; end;
	local addButton = Common.Button(addGeo.frame, "Add hair geoset row", 140, NewHairGeoset, "Make a CharHairGeosets row for this hair style");
	addButton:SetPoint("TOPLEFT", addGeo.frame, "TOPLEFT", 0, -2);

	local facialHeader = form:Header("Facial geosets (CharacterFacialHairStyles, read only)");
	facialHeader.visible = function(data) return data and Num(data.m_baseSection) == CE.FACIAL; end;
	local facialNote = form:Note(function(data)
		local geosets = data and CE.Index(state.race, state.sex).facial[Num(data.m_variationIndex)];

		if ( not geosets ) then
			return "No CharacterFacialHairStyles row for this variation, the style shows no meshes";
		end

		local parts = {};

		for slot, label in ipairs(FACIAL_GEOSETS) do
			table.insert(parts, format("%s %d", label, Num(geosets[slot])));
		end

		return table.concat(parts, ", ");
	end, 34);
	facialNote.visible = facialHeader.visible;

	page.Refresh = function(self, doc, hiddenBy)
		local data;

		if ( doc ) then
			data = {};

			for key, value in pairs(doc.values) do
				data[key] = value;
			end

			data.hiddenBy = hiddenBy;
			local geoDoc = Num(doc.values.m_baseSection) == CE.HAIR and HairGeosetDoc(Num(doc.values.m_variationIndex));

			if ( geoDoc ) then
				data.geoId = geoDoc.id;
				data.geo_m_geosetID = geoDoc.values.m_geosetID;
				data.geo_m_showscalp = geoDoc.values.m_showscalp;
			end
		end

		local height = form:Refresh(data);

		for slot = 0, 2 do
			local label = textures[slot].frame:GetRegions();

			if ( label and label.SetText ) then
				local names = data and CE.TEXTURES[Num(data.m_baseSection)];
				label:SetText(names and names[slot + 1] or ("Texture "..(slot + 1)));
			end
		end

		for _, item in ipairs({ variation, color }) do
			local label = item.frame:GetRegions();

			if ( label and label.SetText ) then
				label:SetText(item.labelFor(data));
			end
		end

		self.child:SetHeight(height + 10);
		self.child:SetWidth(max(380, (self.scroll:GetWidth() or 480) - 14));
		self.scroll.UpdateRange();
	end;
end

local function BuildSections(parent)
	local panel = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationSections"), parent);
	local header = BuildHeader(panel);
	local holder = BuildPreview(panel, header, ROWS_PREVIEW_HEIGHT);

	local names = {};

	for _, section in ipairs(CE.TABS) do
		table.insert(names, CE.SECTIONS[section]);
	end

	panel.tabs = Common.CreateTabs(panel, names, function(index)
		state.section = CE.TABS[index];
		CE.Changed();
	end);
	panel.tabs.tabs[1]:SetPoint("TOPLEFT", holder, "BOTTOMLEFT", 0, -6);

	panel.list = NoggitListBox_Create(panel, 20, function(row)
		row.id = NoggitUI_FontString(row, "");
		row.id:SetPoint("LEFT", row, "LEFT", 6, 0);
		row.id:SetWidth(52);
		NoggitText_SetColor(row.id, NOGGIT_COLOR_DISABLED);
		row.text = NoggitUI_FontString(row, "");
		row.text:SetPoint("LEFT", row, "LEFT", 62, 0);
		row.text:SetPoint("RIGHT", row, "RIGHT", -150, 0);
		row.tags = NoggitUI_FontString(row, "", nil, "RIGHT");
		row.tags:SetPoint("RIGHT", row, "RIGHT", -4, 0);
		row.tags:SetWidth(144);
		NoggitText_SetColor(row.tags, NOGGIT_COLOR_DISABLED);
	end, function(row, item)
		if ( item.candidate ) then
			row.id:SetText(item.candidate == "facial" and "" or "|cff60d060new|r");
			row.text:SetText(CE.CandidateText(item));
			row.tags:SetText(item.candidate == "facial" and "read only" or "click to add");
			return;
		end

		local doc = store:Find("CharSections", item.id);
		local dirty = doc and store:IsDirty(doc);
		row.id:SetText((dirty and "|cffffcc00*|r" or "")..item.id);
		row.text:SetText(item.active and CE.RowText(item) or "|cff808080"..CE.RowText(item).." (hidden)|r");
		row.tags:SetText(CE.FlagTags(item.flags));
	end);
	panel.list:SetHeight(ROW_LIST_HEIGHT);
	panel.list:SetPoint("TOPLEFT", panel.tabs.tabs[1], "BOTTOMLEFT", 0, -6);
	panel.list:SetPoint("RIGHT", panel, "RIGHT", -6, 0);
	panel.list.onSelect = function(item)
		if ( item.candidate ) then
			AddCandidate(item);
			return;
		end

		state.rowId = item.id;
		CE.ShowRow(item);
		CE.Changed();
	end;
	Common.Tooltip(panel.list, "Click a row to edit it and see it on the preview. Green rows were found by Discover, clicking one makes an unsaved row for it");

	local actions = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationActions"), panel);
	actions:SetHeight(22);
	actions:SetPoint("TOPLEFT", panel.list, "BOTTOMLEFT", 0, -4);
	actions:SetPoint("TOPRIGHT", panel.list, "BOTTOMRIGHT", 0, -4);

	local newColor = Common.Button(actions, "New color", 80, function() NewRow("color"); end, "Copy the selected row as the next free color of its variation");
	newColor:SetPoint("LEFT", actions, "LEFT", 0, 0);
	local newVariation = Common.Button(actions, "New variation", 100, function() NewRow("variation"); end, "Copy the selected row as the next free variation");
	newVariation:SetPoint("LEFT", newColor, "RIGHT", 4, 0);
	local discover = Common.Button(actions, "Discover", 76, Discover, "Look for texture sets on disk with no CharSections row and model geosets no style uses, for this race and sex. Stock models only, HD art comes from the manifest");
	discover:SetPoint("LEFT", newVariation, "RIGHT", 10, 0);
	local addAll = Common.Button(actions, "Add found", 84, AddAllFound, "Make unsaved rows for every texture set Discover found in this section");
	addAll:SetPoint("LEFT", discover, "RIGHT", 4, 0);
	local looks = Common.Button(actions, "Looks", 60, function() GameEditor_SetWorkspace("customization", "looks"); end, "Open the look tool with this look to try it on units in the world");
	looks:SetPoint("RIGHT", actions, "RIGHT", 0, 0);

	local bar = BuildBar(panel);

	local page = CreateFrame("Frame", NoggitUI_NewName("GameEditorCustomizationForm"), panel);
	page:SetPoint("TOPLEFT", actions, "BOTTOMLEFT", 0, -6);
	page:SetPoint("RIGHT", panel, "RIGHT", -6, 0);
	page:SetPoint("BOTTOM", bar, "TOP", 0, 6);
	page.scroll, page.child = GameEditor_CreateScrollFrame(page);
	page.scroll:SetAllPoints(page);
	page.child:SetWidth(FORM_WIDTH + 10);
	BuildRowForm(page);

	panel.Refresh = function(self)
		if ( not self:IsShown() ) then
			return;
		end

		self:RefreshHeader();

		for index, section in ipairs(CE.TABS) do
			if ( section == state.section and self.tabs.current ~= index ) then
				self.tabs.current = index;

				for _, tab in ipairs(self.tabs.tabs) do
					tab.selected = tab.index == index;
					NoggitTab_Refresh(tab);
				end
			end
		end

		local rows = SectionRows();
		local selected;
		local doc = SelectedDoc();
		local hiddenBy;

		for position, row in ipairs(rows) do
			if ( doc and row.id == doc.id ) then
				selected = position;

				if ( not row.active ) then
					local active = CE.Slot(CE.Index(state.race, state.sex), row.section, row.variation, row.color);
					hiddenBy = active and active.id;
				end
			end
		end

		local items = {};

		for _, row in ipairs(rows) do
			table.insert(items, row);
		end

		local candidates = CE.Candidates(state.race, state.sex, state.section);

		for _, item in ipairs(candidates) do
			table.insert(items, item);
		end

		NoggitListBox_SetItems(self.list, items, true);
		self.list.selected = selected;
		NoggitListBox_Refresh(self.list);

		ShowPreview(self);
		page:Refresh(doc, hiddenBy);
		self.RefreshBar(format("%d %s rows for %s %s%s", #rows, string.lower(CE.SECTIONS[state.section] or ""), DE.RaceName(state.race), CE.SEXES[state.sex] or "?",
			#candidates > 0 and format(", |cff60d060%d found|r", #candidates) or ""));
	end;

	panel:SetScript("OnShow", function(self) self:Refresh(); end);
	panels.sections = panel;
	return panel;
end

-- Refs ---------------------------------------------------------------------------------------------------------------------

GameEditor_RefOpeners["dbc:CharSections"] = function(id) CE.OpenRow(id); end;

-- Workspace ----------------------------------------------------------------------------------------------------------------

local separator = { separator = true };

local function BuildMenus()
	return {
		{
			title = "Customization",
			{ text = "Load from target", onClick = function() CE.ReadFrom("target"); end },
			{ text = "Random look", onClick = CE.Randomize },
			separator,
			{ text = "Show on target", onClick = function() CE.ApplyTo("target"); end },
			{ text = "Show on selection", onClick = function() CE.ApplyTo("selection"); end },
			{ text = "Show on me", onClick = function() CE.ApplyTo("player"); end },
			{ text = "Reset target", onClick = function() CE.ResetUnit("target"); end },
			{ text = "Clear every editor look", onClick = CE.ClearAll },
			separator,
			{ text = "New color row", onClick = function() NewRow("color"); end },
			{ text = "New variation row", onClick = function() NewRow("variation"); end },
			{ text = "Discover rows and geosets", onClick = Discover },
			{ text = "Add every found row in this section", onClick = AddAllFound },
			{ text = "Save", shortcut = "Ctrl+S", onClick = Save },
			{ text = "Revert", onClick = Revert },
		},
	};
end

local function BuildStatus()
	local cells = { format("%s %s", DE.RaceName(state.race), CE.SEXES[state.sex] or "?") };
	local dirty = DirtyCount();

	if ( dirty > 0 ) then
		table.insert(cells, format("|cffffcc00%d unsaved|r", dirty));
	end

	return cells;
end

GameEditor_RegisterWorkspace({
	key = "customization",
	title = "Customizations",
	category = "Visuals",
	order = 11,
	-- Holds model previews, which draw in the wrong place inside a clip frame.
	noClip = true,
	dockWidth = 540,
	tools = {
		{ key = "looks", name = "Looks", icon = 0xF8DA, build = BuildLooks },
		{ key = "sections", name = "CharSections rows", icon = 0xF8DB, build = BuildSections },
	},
	menus = BuildMenus,
	keys = {
		{ "Ctrl+S", "Save the changed CharSections and hair geoset rows" },
		{ "Ctrl+R", "Random look" },
		{ "Drag in the preview", "Turn the model, Shift or right drag moves it" },
	},
	onHotkey = function(key)
		if ( key == "CTRL-S" ) then
			Save();
			return true;
		elseif ( key == "CTRL-R" ) then
			CE.Randomize();
			return true;
		end

		return false;
	end,
	status = BuildStatus,
});
