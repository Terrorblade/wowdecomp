-- Server collision workspace: draws the local copy of the server mmaps and vmaps and tests server paths on them.

local Common = GameEditorObject;

local LABEL_WIDTH = 96;
local UPDATE_TIME = 0.25;

-- NavTerrainFlag bits from the server's MapDefines.h.
local NAV_FLAGS = {
	{ bit = 0x01, name = "Ground" },
	{ bit = 0x02, name = "Steep ground" },
	{ bit = 0x04, name = "Water" },
	{ bit = 0x08, name = "Magma / slime" },
	{ bit = 0x10, name = "Shallow liquid" },
};

-- The include flags the server's PathGenerator::CreateFilter and UpdateFilter build.
local PROFILES = {
	{ name = "Walking creature", include = 0x11, tip = "CanWalk: ground and shallow liquid" },
	{ name = "Walking creature in combat", include = 0x13, tip = "In combat or evading the server adds steep ground" },
	{ name = "Amphibious creature", include = 0x1D, tip = "CanWalk and CanEnterWater" },
	{ name = "Swimming creature", include = 0x1C, tip = "CanEnterWater only" },
	{ name = "Player", include = 0x1D, tip = "Players path on everything but steep ground" },
};

local panels = {};
local lastRevision;
local lastBuildId = 0;
local elapsed = 0;

local function Tip(widget, text)
	widget:HookScript("OnEnter", function(self) NoggitTooltip_Show(self, text); end);
	widget:HookScript("OnLeave", NoggitTooltip_Hide);
end

local function Header(child, y, text)
	local label = Common.Label(child, text, "NoggitFontBold", NOGGIT_COLOR_GOLD);
	label:SetPoint("TOPLEFT", child, "TOPLEFT", 6, y);
	local line = NoggitSeparator_Create(child);
	line:SetPoint("LEFT", label, "RIGHT", 6, 0);
	line:SetPoint("RIGHT", child, "RIGHT", -6, 0);
	return y - 22;
end

local function Paragraph(child, y, height)
	local text = Common.Paragraph(child, "");
	text:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	text:SetPoint("TOPRIGHT", child, "TOPRIGHT", -8, y);
	text:SetHeight(height);
	return text, y - height - 6;
end

local function Format(value, decimals)
	return format("%."..(decimals or 1).."f", tonumber(value) or 0);
end

local function HasBit(value, flag)
	return bit.band(value or 0, flag) ~= 0;
end

-- Sections ------------------------------------------------------------------------------------------------

local function BuildData(panel, y)
	local child, widgets = panel.child, panel.widgets;
	y = Header(child, y, "Server data folder");

	widgets.path = NoggitLineEdit_Create(child, 300);
	widgets.path:SetHeight(22);
	widgets.path:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	widgets.path:SetPoint("TOPRIGHT", child, "TOPRIGHT", -8, y);
	widgets.path:SetText(CollisionEditor_GetDataPath() or "");
	widgets.path:SetScript("OnEscapePressed", function(self) self:ClearFocus(); end);
	widgets.path:SetScript("OnEnterPressed", function(self)
		self:ClearFocus();
		panel.applyPath();
	end);
	y = y - 28;

	panel.applyPath = function()
		local found = CollisionEditor_SetDataPath(widgets.path:GetText() or "");
		local path = CollisionEditor_GetDataPath() or "";
		widgets.path:SetText(path);

		if ( found ) then
			GameEditor_Notify("Collision data folder set", "info");
		else
			GameEditor_Notify("No mmaps or vmaps folder under "..path, "error");
		end
	end;

	local apply = Common.Button(child, "Use folder", 90, panel.applyPath, "The folder that holds the server's maps, vmaps and mmaps folders, leave it empty for the game folder");
	apply:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	local reload = Common.Button(child, "Reload", 70, function()
		CollisionEditor_Reload();
		GameEditor_Notify("Collision data reloaded from disk", "info");
	end, "Read every tile of this map again, after replacing files in the folder");
	reload:SetPoint("LEFT", apply, "RIGHT", 4, 0);
	local debug = Common.Button(child, "Copy debug info", 110, function()
		local path, copied = CollisionEditor_DebugReport();

		if ( copied ) then
			GameEditor_Notify("Collision debug info copied to the clipboard and saved to "..(path or ""), "info");
		else
			GameEditor_Notify("Collision debug info saved to "..(path or ""), "info");
		end
	end, "Stand where the navmesh or vmaps are missing, then press this and paste the result. It lists the map, positions, the tile files looked for and what loaded.");
	debug:SetPoint("LEFT", reload, "RIGHT", 4, 0);
	y = y - 28;

	local rebuild = Common.Button(child, "Rebuild tile", 90, function()
		CollisionEditor_RebuildTiles(0);
	end, "Build the navmesh tile under the camera again from the maps and vmaps folders and write its .mmtile. The first rebuild of a tile keeps the old file in mmaps\\backup.");
	rebuild:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	local rebuildArea = Common.Button(child, "Rebuild 3x3", 90, function()
		CollisionEditor_RebuildTiles(1);
	end, "Rebuild the tile under the camera and the eight around it, nearest first");
	rebuildArea:SetPoint("LEFT", rebuild, "RIGHT", 4, 0);
	local cancel = Common.Button(child, "Cancel queue", 100, function()
		CollisionEditor_CancelBuilds();
	end, "Drop the tiles still waiting, the one building finishes");
	cancel:SetPoint("LEFT", rebuildArea, "RIGHT", 4, 0);
	y = y - 28;

	widgets.dataInfo, y = Paragraph(child, y, 92);
	return y;
end

local function DisplayBox(panel, x, y, text, name, tip)
	local display = CollisionEditor_GetDisplay() or {};
	local box = NoggitCheckBox_Create(panel.child, text, display[name], function(_, checked)
		CollisionEditor_SetDisplay(name, checked);
	end);
	box:SetPoint("TOPLEFT", panel.child, "TOPLEFT", x, y);
	panel.widgets["display_"..name] = box;

	if ( tip ) then
		Tip(box, tip);
	end

	return box;
end

local function BuildDisplay(panel, y)
	local child, widgets = panel.child, panel.widgets;
	y = Header(child, y, "Display");

	DisplayBox(panel, 8, y, "Navmesh polygons", "navPolys", "Filled by area: green ground, orange steep, blue water, red magma or slime, cyan shallow liquid, dark red unusable");
	DisplayBox(panel, 190, y, "Navmesh edges", "navEdges", "White walls, yellow tile portals, faint inner edges, magenta off-mesh links");
	y = y - 24;
	DisplayBox(panel, 8, y, "Vmap geometry", "vmapFill", "Server collision models: purple WMOs, orange M2 doodads");
	DisplayBox(panel, 190, y, "Vmap wireframe", "vmapWire", "Triangle edges of the vmap models, rebuilds the loaded vmap tiles");
	y = y - 24;
	DisplayBox(panel, 8, y, "Color vmaps by slope", "slopeColors", "As the mmaps generator sees each face: green walkable, orange steep ground, red too steep");
	DisplayBox(panel, 190, y, "See through", "xray", "Draw the overlay over the world instead of depth tested");
	y = y - 24;
	DisplayBox(panel, 8, y, "Path corridor", "corridor", "Highlight the polygons the path query walked through");
	y = y - 26;

	local label = Common.Label(child, "View radius");
	label:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y - 4);
	widgets.radius = NoggitSpinBox_Create(child, 90, 20, 1000, 10, 0, function(_, value)
		CollisionEditor_SetDisplay("radius", value);
	end);
	widgets.radius:SetPoint("TOPLEFT", child, "TOPLEFT", LABEL_WIDTH + 12, y);
	NoggitSpinBox_SetValue(widgets.radius, (CollisionEditor_GetDisplay() or {}).radius or 120, true);
	return y - 30;
end

local function BuildInspect(panel, y)
	local child, widgets = panel.child, panel.widgets;
	y = Header(child, y, "Under the mouse");
	widgets.hover, y = Paragraph(child, y, 92);

	y = Header(child, y, "Selection");
	local hint = Common.Paragraph(child, "Click a navmesh polygon or a vmap model to select it.");
	hint:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	hint:SetPoint("TOPRIGHT", child, "TOPRIGHT", -8, y);
	y = y - 20;

	widgets.selection, y = Paragraph(child, y, 110);
	local clear = Common.Button(child, "Clear selection", 110, CollisionEditor_ClearSelection);
	clear:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	return y - 30;
end

local function PathSetting(name, value)
	CollisionEditor_SetPathSetting(name, value);
end

local function BuildPath(panel, y)
	local child, widgets = panel.child, panel.widgets;
	y = Header(child, y, "Path test");

	local hint = Common.Paragraph(child, "Click to place the end, Shift+click to place the start. Runs the server's PathGenerator navmesh query on the local mmaps.");
	hint:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	hint:SetPoint("TOPRIGHT", child, "TOPRIGHT", -8, y);
	hint:SetHeight(30);
	y = y - 36;

	local fromPlayer = Common.Button(child, "Start at character", 120, function()
		if ( not CollisionEditor_PathFromPlayer() ) then
			GameEditor_Notify("Your character position is not available", "error");
		end
	end, "Put the start where your character stands");
	fromPlayer:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	local swap = Common.Button(child, "Swap", 60, CollisionEditor_SwapPath, "Swap start and end");
	swap:SetPoint("LEFT", fromPlayer, "RIGHT", 4, 0);
	local clear = Common.Button(child, "Clear", 60, CollisionEditor_ClearPath, "Remove both points");
	clear:SetPoint("LEFT", swap, "RIGHT", 4, 0);
	y = y - 30;

	y = Header(child, y, "Movement profile");
	local settings = CollisionEditor_GetPathSettings() or {};
	widgets.profiles = {};
	local group = {};

	for index, profile in ipairs(PROFILES) do
		local box = NoggitCheckBox_Create(child, profile.name, settings.include == profile.include, function(_, checked)
			if ( checked ) then
				PathSetting("include", profile.include);
				panel.refreshFlags();
			end
		end, group);
		box:SetPoint("TOPLEFT", child, "TOPLEFT", index % 2 == 1 and 8 or 190, y);
		Tip(box, profile.tip);
		widgets.profiles[index] = box;

		if ( index % 2 == 0 ) then
			y = y - 22;
		end
	end

	y = y - 26;
	local flagsLabel = Common.Label(child, "Include flags", nil, NOGGIT_COLOR_DISABLED);
	flagsLabel:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	y = y - 18;
	widgets.flags = {};

	for index, flag in ipairs(NAV_FLAGS) do
		local box = NoggitCheckBox_Create(child, flag.name, HasBit(settings.include, flag.bit), function(_, checked)
			local current = (CollisionEditor_GetPathSettings() or {}).include or 0;
			local include = checked and bit.bor(current, flag.bit) or bit.band(current, bit.bnot(flag.bit));
			PathSetting("include", include);
			panel.refreshFlags();
		end);
		box:SetPoint("TOPLEFT", child, "TOPLEFT", index % 2 == 1 and 8 or 190, y);
		widgets.flags[index] = box;

		if ( index % 2 == 0 ) then
			y = y - 22;
		end
	end

	y = y - 26;
	widgets.straight = NoggitCheckBox_Create(child, "Straight path", settings.straight, function(_, checked) PathSetting("straight", checked); end);
	widgets.straight:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y);
	Tip(widgets.straight, "findStraightPath corners instead of the 4 yard FindSmoothPath steps (SetUseStraightPath on the server)");
	widgets.raycast = NoggitCheckBox_Create(child, "Raycast", settings.raycast, function(_, checked) PathSetting("raycast", checked); end);
	widgets.raycast:SetPoint("TOPLEFT", child, "TOPLEFT", 190, y);
	Tip(widgets.raycast, "A navmesh raycast that stops at the first wall (SetUseRaycast, used by charges and knockbacks)");
	y = y - 26;

	local limitLabel = Common.Label(child, "Point limit");
	limitLabel:SetPoint("TOPLEFT", child, "TOPLEFT", 8, y - 4);
	widgets.limit = NoggitSpinBox_Create(child, 90, 2, 74, 1, 0, function(_, value) PathSetting("limit", value); end);
	widgets.limit:SetPoint("TOPLEFT", child, "TOPLEFT", LABEL_WIDTH + 12, y);
	NoggitSpinBox_SetValue(widgets.limit, settings.limit or 74, true);
	Tip(widgets.limit, "SetPathLengthLimit: 74 points is the server maximum, a path that needs more comes back SHORT");
	y = y - 30;

	panel.refreshFlags = function()
		local include = (CollisionEditor_GetPathSettings() or {}).include or 0;

		for index, flag in ipairs(NAV_FLAGS) do
			NoggitCheckBox_SetChecked(widgets.flags[index], HasBit(include, flag.bit));
		end

		for index, profile in ipairs(PROFILES) do
			NoggitCheckBox_SetChecked(widgets.profiles[index], profile.include == include);
		end
	end;

	y = Header(child, y, "Result");
	widgets.result, y = Paragraph(child, y, 120);
	return y;
end

-- Refresh -------------------------------------------------------------------------------------------------

local function DataText()
	local state = CollisionEditor_GetState() or {};
	local lines = {};

	if ( (state.dataPath or "") == "" ) then
		return "|cffff6060Set the folder that holds the server data (maps, vmaps, mmaps).|r";
	end

	if ( (state.mapId or -1) < 0 ) then
		return "No map loaded";
	end

	table.insert(lines, format("Map %03d, grid %d, %d", state.mapId, state.gridX or 0, state.gridY or 0));

	if ( state.navOpen ) then
		table.insert(lines, format("mmaps: %d tiles loaded, %d missing", state.navTiles or 0, state.navMissing or 0));
	else
		table.insert(lines, "|cffff6060mmaps: "..(state.navError or "not loaded").."|r");
	end

	if ( state.vmapOpen ) then
		table.insert(lines, format("vmaps: %d tiles, %d spawns, %d models (%d missing)", state.vmapTiles or 0, state.vmapSpawns or 0, state.vmapModels or 0, state.vmapMissing or 0));
	else
		table.insert(lines, "|cffff6060vmaps: "..(state.vmapError or "not loaded").."|r");
	end

	if ( state.navOpen and (state.navError or "") ~= "" ) then
		table.insert(lines, "|cffffa040"..state.navError.."|r");
	end

	local build = CollisionEditor_GetBuild() or {};

	if ( build.busy ) then
		table.insert(lines, format("|cff40c0ffRebuilding tile %d,%d, %d queued|r", build.gridX or 0, build.gridY or 0, build.queued or 0));
	end

	return table.concat(lines, "\n");
end

local function FlagNames(value)
	local names = {};

	for _, flag in ipairs(NAV_FLAGS) do
		if ( HasBit(value, flag.bit) ) then
			table.insert(names, flag.name);
		end
	end

	return #names > 0 and table.concat(names, ", ") or "none (unusable)";
end

local function PickText(pick)
	if ( not pick ) then
		return "Nothing";
	end

	local lines = {};

	if ( pick.kind == "poly" ) then
		table.insert(lines, (pick.offMesh and "Off-mesh connection " or "Polygon ")..pick.ref);
		table.insert(lines, format("Area %d %s", pick.area, pick.areaName));
		table.insert(lines, format("Flags 0x%02X %s", pick.flags, FlagNames(pick.flags)));
		table.insert(lines, format("Tile %d, %d  poly %d  %d verts", pick.tileX, pick.tileY, pick.index, pick.verts));
	else
		table.insert(lines, (pick.m2 and "M2 " or "WMO ")..(pick.name or ""));
		table.insert(lines, format("Unique id %d  adt %d  tree index %d", pick.id, pick.adtId, pick.treeIndex));
		table.insert(lines, format("Position %s, %s, %s  scale %s", Format(pick.posX), Format(pick.posY), Format(pick.posZ), Format(pick.scale, 2)));
		table.insert(lines, format("Rotation %s, %s, %s  %d triangles", Format(pick.rotX), Format(pick.rotY), Format(pick.rotZ), pick.triangles));

		if ( pick.modelMissing ) then
			table.insert(lines, "|cffff6060The .vmo model is missing|r");
		end
	end

	table.insert(lines, format("At %s, %s, %s", Format(pick.hitX, 2), Format(pick.hitY, 2), Format(pick.hitZ, 2)));
	return table.concat(lines, "\n");
end

local function PathText()
	local path = CollisionEditor_GetPath() or {};
	local lines = {};

	if ( not path.hasStart or not path.hasEnd ) then
		return (path.hasStart and "Start placed, click to place the end." or "Shift+click the start, click the end.");
	end

	table.insert(lines, path.typeText or "");
	table.insert(lines, format("%d points, %d polygons, %s yards", path.points or 0, path.polys or 0, Format(path.length)));
	table.insert(lines, format("Start %s yd from the mesh, end %s yd", Format(path.startDistance, 2), Format(path.endDistance, 2)));

	if ( path.noTile ) then
		table.insert(lines, "|cffff6060Start or end has no loaded tile, the server would not use the navmesh|r");
	end

	if ( path.budgetExhausted ) then
		table.insert(lines, "|cffffa040Detour ran out of search nodes (2048) or path slots (74)|r");
	end

	table.insert(lines, "|cff909090Heights are the raw Detour points, the server then snaps each one to the ground.|r");
	return table.concat(lines, "\n");
end

local function Refresh(force)
	local revision = CollisionEditor_GetRevision();

	if ( not force and revision == lastRevision ) then
		return;
	end

	lastRevision = revision;
	local build = CollisionEditor_GetBuild() or {};

	if ( (build.lastId or 0) > 0 and build.lastId ~= lastBuildId ) then
		GameEditor_Notify(format("%s (%.1fs)", build.lastMessage or "", build.lastSeconds or 0), build.lastOk and "info" or "error");

		lastBuildId = build.lastId;
	end

	local dataText = DataText();
	local hoverText = PickText(CollisionEditor_GetHover());
	local selectionText = PickText(CollisionEditor_GetSelection());
	local pathText = PathText();

	for _, panel in pairs(panels) do
		local widgets = panel.widgets;

		if ( widgets.dataInfo ) then
			widgets.dataInfo:SetText(dataText);
		end

		if ( widgets.hover ) then
			widgets.hover:SetText(hoverText);
		end

		if ( widgets.selection ) then
			widgets.selection:SetText(selectionText);
		end

		if ( widgets.result ) then
			widgets.result:SetText(pathText);
		end

		local display = CollisionEditor_GetDisplay() or {};

		for name, value in pairs(display) do
			local box = widgets["display_"..name];

			if ( box and type(value) == "boolean" and box.checked ~= value ) then
				NoggitCheckBox_SetChecked(box, value);
			end
		end
	end
end

local function BuildPanel(parent, key, sections)
	local frame = CreateFrame("Frame", "GameEditorCollisionPanel_"..key, parent);
	local scroll, child = GameEditor_CreateScrollFrame(frame);
	scroll:SetPoint("TOPLEFT", frame, "TOPLEFT", 0, -2);
	scroll:SetPoint("BOTTOMRIGHT", frame, "BOTTOMRIGHT", 0, 2);

	local panel = { frame = frame, child = child, widgets = {} };
	panels[key] = panel;

	local y = -4;

	for _, section in ipairs(sections) do
		y = section(panel, y);
	end

	child:SetHeight(-y + 8);
	scroll.UpdateRange();
	Refresh(true);
	return frame;
end

-- Menus and status ----------------------------------------------------------------------------------------

local function ToggleDisplay(text, name)
	return {
		text = text,
		checked = function() return (CollisionEditor_GetDisplay() or {})[name]; end,
		onClick = function()
			local display = CollisionEditor_GetDisplay() or {};
			CollisionEditor_SetDisplay(name, not display[name]);
			Refresh(true);
		end,
	};
end

local function BuildMenus()
	return {
		{
			title = "Collision",
			{ text = "Reload the map from disk", onClick = function() CollisionEditor_Reload(); end },
			{ separator = true },
			{ text = "Path start at character", onClick = function() CollisionEditor_PathFromPlayer(); end },
			{ text = "Swap path start and end", onClick = CollisionEditor_SwapPath },
			{ text = "Clear the path", onClick = CollisionEditor_ClearPath },
		},
		{
			title = "View",
			ToggleDisplay("Navmesh polygons", "navPolys"),
			ToggleDisplay("Navmesh edges", "navEdges"),
			ToggleDisplay("Vmap geometry", "vmapFill"),
			ToggleDisplay("Vmap wireframe", "vmapWire"),
			ToggleDisplay("Color vmaps by slope", "slopeColors"),
			ToggleDisplay("See through", "xray"),
			ToggleDisplay("Path corridor", "corridor"),
		},
	};
end

local function BuildStatus()
	local state = CollisionEditor_GetState() or {};
	local path = CollisionEditor_GetPath() or {};
	local cells = {};

	if ( (state.mapId or -1) >= 0 ) then
		table.insert(cells, format("Map %03d grid %d,%d", state.mapId, state.gridX or 0, state.gridY or 0));
		table.insert(cells, format("%d navmesh tiles, %d vmap tiles", state.navTiles or 0, state.vmapTiles or 0));
	end

	if ( path.hasStart and path.hasEnd ) then
		table.insert(cells, (path.typeText or "")..format(", %s yd", Format(path.length)));
	end

	return cells;
end

GameEditor_RegisterWorkspace({
	key = "collision",
	title = "Server Collision",
	order = 13,
	fullOnly = true,
	dockWidth = 400,
	tools = {
		{ key = "collision.view", name = "Inspect", icon = 0xF8DB, build = function(parent)
			return BuildPanel(parent, "view", { BuildData, BuildDisplay, BuildInspect });
		end },
		{ key = "collision.path", name = "Path test", icon = 0xF8D8, build = function(parent)
			return BuildPanel(parent, "path", { BuildPath, BuildDisplay });
		end },
	},
	menus = BuildMenus,
	onActivate = function()
		CollisionEditor_SetActive(true);
		Refresh(true);
	end,
	onDeactivate = function()
		CollisionEditor_SetActive(false);
	end,
	onUpdate = function(delta)
		elapsed = elapsed + (delta or 0);

		if ( elapsed >= UPDATE_TIME ) then
			elapsed = 0;
			Refresh();
		end
	end,
	status = BuildStatus,
});
