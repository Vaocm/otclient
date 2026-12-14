-- Soul Eater phone HUD (kit souleater_mobile_hud_v1) and phone menu.
-- Only packed into the Android test APK (android/souleater-mobile in the client fork).
-- The PC client never gets this file, and it does nothing unless the game runs on a phone.
-- It reuses the client's own walking, action bar 1 (spells/potions) and containers;
-- it only hides the PC pieces and draws the touch HUD on top.

local IMG = '/mods/souleater_mobile/hud/'
local REF_H = 310 -- the kit's reference screen height in dp
local function P(asset) return IMG .. (asset:gsub('^.*/', '')) end

local root, hud, panel, bag
local s = 3 -- dp -> ui pixels, set from the screen height
local widgets = {}
local slotButtons = {}
local turnMode = false
local fillMode = false
local chatOpen = false
local sidePanelsOpen = false
local lastTurn = 0
local refreshEvent

-- name on the button, then the windows to try in order: { module, function }
local ENTRIES = {
  { 'Store',            { { 'game_store', 'toggle' }, { 'game_shop', 'toggle' } } },
  { 'Starlight',        { { 'game_starlight', 'toggle' } } },
  { 'Pet',              { { 'game_emberkit', 'toggle' } } },
  { 'Wheel of Luck',    { { 'game_luckwheel', 'toggle' } } },
  { 'Equipment',        { { 'game_inventory', 'toggle' } } },
  { 'Battle List',      { { 'game_battle', 'toggle' } } },
  { 'Skills',           { { 'game_skills', 'toggle' } } },
  { 'Quest Log',        { { 'game_questlog', 'show' } } },
  { 'Prey',             { { 'game_prey', 'toggle' } } },
  { 'Wheel of Destiny', { { 'game_wheel', 'toggle' } } },
  { 'Cyclopedia',       { { 'game_cyclopedia', 'toggle' } } },
  { 'Options',          { { 'client_options', 'toggle' } } },
  { 'Logout',           { { 'game_interface', 'tryLogout' } } },
  { 'Close',            nil },
}

local function log(msg)
  pcall(g_logger.warning, '[souleater_mobile] ' .. tostring(msg))
end

local function try(what, fn, ...)
  local ok, err = pcall(fn, ...)
  if not ok then log(what .. ': ' .. tostring(err)) end
  return ok
end

local function openFirst(name, targets)
  for _, target in ipairs(targets) do
    local mod = modules[target[1]]
    local fn = mod and mod[target[2]]
    if type(fn) == 'function' then
      try(name, fn)
      return
    end
  end
  log(name .. ': window not available')
end

local function dp(v) return math.floor(v * s + 0.5) end

local function gi() return modules.game_interface end

local function call(getter, method, ...)
  local g = gi()
  if not g or type(g[getter]) ~= 'function' then return end
  local args = { ... }
  try(getter .. ':' .. method, function()
    local w = g[getter]()
    if w and w[method] then w[method](w, unpack(args)) end
  end)
end

-------------------------------------------------------------------------------
-- building blocks
-------------------------------------------------------------------------------

local function place(w, anchor, x, y, width, height)
  w:setSize({ width = dp(width), height = dp(height) })
  if anchor == 'top-left' or anchor == 'top-right' then
    w:addAnchor(AnchorTop, 'parent', AnchorTop)
    w:setMarginTop(dp(y))
  else
    w:addAnchor(AnchorBottom, 'parent', AnchorBottom)
    w:setMarginBottom(dp(y))
  end
  if anchor == 'top-left' or anchor == 'bottom-left' then
    w:addAnchor(AnchorLeft, 'parent', AnchorLeft)
    w:setMarginLeft(dp(x))
  else
    w:addAnchor(AnchorRight, 'parent', AnchorRight)
    w:setMarginRight(dp(x))
  end
end

local function image(parent, asset)
  local w = g_ui.createWidget('UIWidget', parent)
  w:setImageSource(P(asset))
  w:setImageSmooth(true)
  w:setPhantom(true)
  return w
end

local function label(parent, text)
  local w = g_ui.createWidget('UIWidget', parent)
  w:setText(text or '')
  w:setColor('#ffffff')
  w:setTextAlign(AlignCenter)
  w:setPhantom(true)
  return w
end

-- A touch button: normal and _pressed image, tap and optional long press.
local function button(id, asset, anchor, x, y, w, h, onTap, onLong)
  local b = g_ui.createWidget('UIWidget', hud)
  b:setId(id)
  b.asset = asset
  b:setImageSource(P(asset .. '.png'))
  b:setImageSmooth(true)
  b:setFocusable(false)
  place(b, anchor, x, y, w, h)
  b.onMousePress = function(self, pos, mb)
    if mb ~= MouseLeftButton then return false end
    self:setImageSource(P(self.asset .. '_pressed.png'))
    self.longDone = false
    if onLong then
      self.longEvent = scheduleEvent(function()
        self.longEvent = nil
        self.longDone = true
        try(id .. ' long', onLong, self, pos)
      end, 600)
    end
    return true
  end
  b.onMouseRelease = function(self, pos, mb)
    if mb ~= MouseLeftButton then return false end
    self:setImageSource(P(self.asset .. '.png'))
    if self.longEvent then removeEvent(self.longEvent); self.longEvent = nil end
    if not self.longDone and self:containsPoint(pos) and onTap then
      try(id, onTap, self)
    end
    return true
  end
  widgets[id] = b
  return b
end

-------------------------------------------------------------------------------
-- map: "fit" keeps 15 x 11 tiles with room for the buttons at the sides,
-- "fill" uses the whole width (fewer rows). Never wider than the 18 tiles the
-- server sends, so no black edges while walking. Z switches between them.
-------------------------------------------------------------------------------

local function applyCamera()
  local g = gi()
  local map = g and g.getMapPanel and g.getMapPanel()
  if not map then return end
  try('camera', function()
    map:setKeepAspectRatio(true)
    map:setLimitVisibleRange(true)
    map:setZoom(11)
    map:setVisibleDimension({ width = 15, height = 11 })
    local parent = map:getParent()
    map:breakAnchors()
    if fillMode then
      local width = parent:getWidth()
      map:setSize({ width = width, height = math.floor(width * 11 / 15) })
      map:addAnchor(AnchorHorizontalCenter, 'parent', AnchorHorizontalCenter)
      map:addAnchor(AnchorVerticalCenter, 'parent', AnchorVerticalCenter)
    else
      map:fill('parent')
    end
    map:setMarginTop(0); map:setMarginBottom(0); map:setMarginLeft(0); map:setMarginRight(0)
  end)
end

-------------------------------------------------------------------------------
-- hide the PC interface; Map shows the PC side panels (minimap, equipment...)
-------------------------------------------------------------------------------

local SIDE = { 'getMainRightPanel', 'getRightPanel', 'getRightExtraPanel', 'getLeftPanel', 'getLeftExtraPanel' }

local function setSidePanels(open)
  sidePanelsOpen = open
  for _, getter in ipairs(SIDE) do call(getter, 'setVisible', open) end
  if open then for _, getter in ipairs(SIDE) do call(getter, 'raise') end end
end

local function setChat(open)
  chatOpen = open
  call('getBottomPanel', 'setVisible', open)
  if open then call('getBottomPanel', 'raise') end
end

local function hidePcInterface()
  if modules.client_topmenu and modules.client_topmenu.hide then try('topmenu', modules.client_topmenu.hide) end
  for _, getter in ipairs({ 'getGameTopStatsBar', 'getGameBottomStatsBar', 'getBottomActionPanel',
                            'getLeftActionPanel', 'getRightActionPanel' }) do
    call(getter, 'setVisible', false)
  end
  if modules.game_shortcuts and modules.game_shortcuts.hide then try('shortcuts', modules.game_shortcuts.hide) end
  setSidePanels(false)
  setChat(false)
end

-------------------------------------------------------------------------------
-- joystick: the client's own joystick does the walking; we only restyle it
-------------------------------------------------------------------------------

local function restyleJoystick()
  local js = modules.game_joystick
  local keypad = js and js.getPanel and js.getPanel()
  if not keypad then return end
  try('joystick', function()
    keypad:breakAnchors()
    keypad:addAnchor(AnchorBottom, 'parent', AnchorBottom)
    keypad:addAnchor(AnchorLeft, 'parent', AnchorLeft)
    keypad:setMarginBottom(dp(30))
    keypad:setMarginLeft(dp(46))
    keypad:setSize({ width = dp(104), height = dp(104) })
    keypad:setImageSource('')
    keypad:setBackgroundColor('alpha')
    if not keypad.seBase then
      local base = g_ui.createWidget('UIWidget', keypad)
      base:setImageSource(P('joystick/joystick_base.png'))
      base:setImageSmooth(true)
      base:setPhantom(true)
      base:fill('parent')
      keypad.seBase = base
    end
    local pointer = keypad:getChildById('pointer')
    if pointer then
      pointer:raise()
      pointer:setImageSource(P('joystick/joystick_knob.png'))
      pointer:setImageSmooth(true)
      pointer:setSize({ width = dp(38), height = dp(38) })
    end
    keypad:show()
    keypad:raise()
  end)
  -- Ctrl: turn on the spot instead of walking
  if js.addOnJoystickMoveListener then
    js.addOnJoystickMoveListener(function(dir)
      if turnMode then
        if dir <= Directions.West and g_clock.millis() - lastTurn > 250 then
          lastTurn = g_clock.millis()
          g_game.turn(dir)
        end
      else
        g_game.walk(dir)
      end
    end)
  end
end

-------------------------------------------------------------------------------
-- spells and potions: the 8 round buttons use action bar 1, slots 1-8.
-- Long press a button to choose what it does (the client's own action menu).
-------------------------------------------------------------------------------

local function actionButton(n)
  local g = gi()
  local panel1 = g and g.getBottomActionPanel and g.getBottomActionPanel()
  return panel1 and panel1:recursiveGetChildById('1.' .. n)
end

local function slotPress(self)
  local ab = actionButton(self.slot)
  if ab and ab.cache and modules.game_actionbar and modules.game_actionbar.onExecuteAction then
    modules.game_actionbar.onExecuteAction(ab, false)
  end
end

local function slotLong(self, pos)
  local ab = actionButton(self.slot)
  if ab and ab.onMouseRelease then
    ab.onMouseRelease(ab, pos, MouseRightButton)
  end
end

local function refreshSlot(b)
  local ab = actionButton(b.slot)
  local spell, itemId = nil, 0
  if ab and ab.item then
    itemId = ab.item.getItemId and ab.item:getItemId() or 0
    local text = ab.item.text
    if text and text:getImageSource() ~= '' then spell = text end
  end
  if spell then
    b.icon:setImageSource(spell:getImageSource())
    b.icon:setImageClip(spell:getImageClip())
    b.icon:show(); b.item:hide()
  elseif itemId > 0 then
    b.item:setItemId(itemId)
    b.item:show(); b.icon:hide()
  else
    b.icon:hide(); b.item:hide()
  end
  local empty = not spell and itemId == 0
  b.asset = empty and b.emptyAsset or b.ringAsset
  b:setImageSource(P(b.asset .. '.png'))
  -- cooldown: copy the action bar's own timer
  local cd = ab and ab.cooldown
  local txt = cd and cd.getText and cd:getText() or ''
  local busy = cd and cd.getPercent and cd:getPercent() < 100 and txt ~= ''
  b.cd:setVisible(busy and true or false)
  b.cdText:setText(busy and txt or '')
end

local function slot(id, n, emptyAsset, ring, anchor, x, y, size)
  local b = button(id, emptyAsset, anchor, x, y, size, size, slotPress, slotLong)
  b.slot = n
  b.emptyAsset = emptyAsset
  b.ringAsset = 'rings/ring_' .. ring
  local icon = g_ui.createWidget('UIWidget', b)
  icon:setPhantom(true); icon:setImageSmooth(true)
  icon:setSize({ width = dp(size * 0.62), height = dp(size * 0.62) })
  icon:addAnchor(AnchorHorizontalCenter, 'parent', AnchorHorizontalCenter)
  icon:addAnchor(AnchorVerticalCenter, 'parent', AnchorVerticalCenter)
  icon:hide()
  b.icon = icon
  local item = g_ui.createWidget('UIItem', b)
  item:setPhantom(true); item:setVirtual(true)
  item:setSize({ width = dp(size * 0.62), height = dp(size * 0.62) })
  item:addAnchor(AnchorHorizontalCenter, 'parent', AnchorHorizontalCenter)
  item:addAnchor(AnchorVerticalCenter, 'parent', AnchorVerticalCenter)
  item:hide()
  b.item = item
  local cd = image(b, 'rings/cooldown_' .. ring .. '.png')
  cd:fill('parent'); cd:hide()
  b.cd = cd
  local cdText = label(b, '')
  cdText:fill('parent')
  b.cdText = cdText
  table.insert(slotButtons, b)
  return b
end

local function refreshSlots()
  for _, b in ipairs(slotButtons) do try('slot ' .. b.slot, refreshSlot, b) end
end

-------------------------------------------------------------------------------
-- targets
-------------------------------------------------------------------------------

local function monstersByDistance()
  local player = g_game.getLocalPlayer()
  if not player then return {} end
  local pos = player:getPosition()
  local list = {}
  for _, c in ipairs(g_map.getSpectators(pos, false) or {}) do
    if c:isMonster() and c:getHealthPercent() > 0 then
      local cp = c:getPosition()
      table.insert(list, { c = c, d = math.max(math.abs(cp.x - pos.x), math.abs(cp.y - pos.y)) })
    end
  end
  table.sort(list, function(a, b) return a.d < b.d end)
  return list
end

local function attackNearest()
  local list = monstersByDistance()
  if list[1] then g_game.attack(list[1].c) end
end

local function nextTarget()
  local list = monstersByDistance()
  if #list == 0 then return end
  local current = g_game.getAttackingCreature()
  local pick = 1
  for i, e in ipairs(list) do
    if current and e.c:getId() == current:getId() then pick = i % #list + 1 end
  end
  g_game.attack(list[pick].c)
end

local function followTarget()
  local current = g_game.getAttackingCreature()
  if current then g_game.follow(current) end
end

-------------------------------------------------------------------------------
-- health and mana
-------------------------------------------------------------------------------

local function refreshBars()
  local p = g_game.getLocalPlayer()
  if not p or not widgets.hpFill then return end
  local function set(fill, text, cur, max)
    local pct = max > 0 and math.min(1, cur / max) or 0
    fill:setWidth(math.max(1, math.floor(dp(140) * pct)))
    text:setText(cur .. ' / ' .. max)
  end
  set(widgets.hpFill, widgets.hpText, p:getHealth(), p:getMaxHealth())
  set(widgets.mpFill, widgets.mpText, p:getMana(), p:getMaxMana())
end

local function bar(asset, y, h)
  local bg = image(hud, 'bars/bar_bg.png')
  place(bg, 'top-left', 66, y, 140, h)
  local fill = image(hud, asset)
  fill:addAnchor(AnchorTop, 'parent', AnchorTop)
  fill:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  fill:setMarginTop(dp(y)); fill:setMarginLeft(dp(66))
  fill:setSize({ width = dp(140), height = dp(h) })
  local text = label(hud, '')
  text:setTextAlign(AlignLeft)
  text:addAnchor(AnchorTop, 'parent', AnchorTop)
  text:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  text:setMarginTop(dp(y) - 6); text:setMarginLeft(dp(212))
  text:setSize({ width = dp(90), height = 14 })
  return fill, text
end

-------------------------------------------------------------------------------
-- backpack panel: the containers you have open, tap = use, long press = look
-------------------------------------------------------------------------------

local function refreshBag()
  if not bag or not bag:isVisible() then return end
  local grid = bag:getChildById('grid')
  grid:destroyChildren()
  local p = g_game.getLocalPlayer()
  local items = {}
  local title = 'Backpack'
  for _, container in pairs(g_game.getContainers() or {}) do
    if #items == 0 then title = container:getName() end
    for _, it in ipairs(container:getItems() or {}) do table.insert(items, it) end
  end
  bag:getChildById('title'):setText(title)
  bag:getChildById('cap'):setText(p and ('Cap ' .. math.floor(p:getFreeCapacity())) or '')
  for i = 1, 24 do
    local cell = g_ui.createWidget('UIWidget', grid)
    cell:setImageSource(P('backpack/bag_slot.png'))
    cell:setImageSmooth(true)
    local it = items[i]
    if it then
      local w = g_ui.createWidget('UIItem', cell)
      w:setItem(it); w:setVirtual(true); w:setPhantom(true)
      w:fill('parent')
      cell.onMousePress = function(self, pos, mb)
        self.longEvent = scheduleEvent(function() self.longEvent = nil; self.longDone = true; g_game.look(it) end, 600)
        self.longDone = false
        return true
      end
      cell.onMouseRelease = function(self, pos, mb)
        if self.longEvent then removeEvent(self.longEvent); self.longEvent = nil end
        if not self.longDone then g_game.use(it) end
        return true
      end
    end
  end
end

local function toggleBag()
  if not bag then return end
  if bag:isVisible() then
    bag:hide()
    widgets.z:show()
    return
  end
  if not next(g_game.getContainers() or {}) then
    local p = g_game.getLocalPlayer()
    local back = p and p:getInventoryItem(InventorySlotBack)
    if back then g_game.open(back) end
  end
  bag:show(); bag:raise()
  widgets.z:hide()
  refreshBag()
  scheduleEvent(refreshBag, 400)
end

local function buildBag()
  bag = g_ui.createWidget('UIWidget', hud)
  bag:setImageSource(P('backpack/bag_panel_9slice.png'))
  bag:setImageBorderTop(dp(1)); bag:setImageBorderBottom(dp(1))
  place(bag, 'top-left', 150, 64, 306, 222)
  local title = label(bag, 'Backpack')
  title:setId('title'); title:setTextAlign(AlignLeft)
  title:addAnchor(AnchorTop, 'parent', AnchorTop); title:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  title:setMarginTop(dp(10)); title:setMarginLeft(dp(12)); title:setSize({ width = dp(150), height = dp(16) })
  local cap = label(bag, '')
  cap:setId('cap'); cap:setColor('#ffffffaa')
  cap:addAnchor(AnchorTop, 'parent', AnchorTop); cap:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  cap:setMarginTop(dp(10)); cap:setMarginLeft(dp(160)); cap:setSize({ width = dp(100), height = dp(16) })
  local grid = g_ui.createWidget('UIWidget', bag)
  grid:setId('grid')
  grid:addAnchor(AnchorTop, 'parent', AnchorTop); grid:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  grid:setMarginTop(dp(36)); grid:setMarginLeft(dp(12))
  grid:setSize({ width = dp(6 * 38 + 5 * 8), height = dp(4 * 38 + 3 * 8) })
  local layout = UIGridLayout.create(grid)
  layout:setCellSize({ width = dp(38), height = dp(38) })
  layout:setCellSpacing(dp(8))
  layout:setNumColumns(6)
  grid:setLayout(layout)
  local close = g_ui.createWidget('UIWidget', bag)
  close:setImageSource(P('buttons/btn_close.png')); close:setImageSmooth(true)
  close:addAnchor(AnchorTop, 'parent', AnchorTop); close:addAnchor(AnchorLeft, 'parent', AnchorLeft)
  close:setMarginTop(dp(6)); close:setMarginLeft(dp(270)); close:setSize({ width = dp(30), height = dp(30) })
  close.onClick = toggleBag
  bag:hide()
end

-------------------------------------------------------------------------------
-- menu (M)
-------------------------------------------------------------------------------

local function togglePanel()
  if not panel then return end
  if panel:isVisible() then panel:hide() else panel:show(); panel:raise() end
end

local function escape()
  if panel and panel:isVisible() then panel:hide(); return end
  if bag and bag:isVisible() then toggleBag(); return end
  if chatOpen then setChat(false); return end
  if sidePanelsOpen then setSidePanels(false); return end
  g_game.cancelAttackAndFollow()
end

-------------------------------------------------------------------------------
-- build
-------------------------------------------------------------------------------

local function buildHud()
  s = math.max(1, rootWidget:getHeight() / REF_H)
  hud = g_ui.createWidget('UIWidget', root)
  hud:fill('parent')
  hud:setPhantom(true)

  button('esc', 'buttons/btn_esc', 'top-left', 14, 12, 44, 44, escape)
  widgets.hpFill, widgets.hpText = bar('bars/bar_hp.png', 18, 5)
  widgets.mpFill, widgets.mpText = bar('bars/bar_mp.png', 27, 3)
  button('m', 'buttons/btn_m', 'top-left', 228, 12, 40, 40, togglePanel)
  button('j', 'buttons/btn_j', 'top-left', 276, 12, 40, 40, function() openFirst('Quest Log', { { 'game_questlog', 'show' } }) end)
  button('backpack', 'buttons/btn_backpack', 'top-left', 324, 12, 40, 40, toggleBag)
  button('map', 'buttons/btn_map', 'top-right', 14, 12, 40, 40, function() setSidePanels(not sidePanelsOpen) end)
  button('chat', 'buttons/btn_chat', 'bottom-left', 14, 14, 38, 38, function() setChat(not chatOpen) end)
  button('z', 'buttons/btn_z', 'bottom-left', 178, 18, 38, 38, function() fillMode = not fillMode; applyCamera() end)

  slot('skill_a', 1, 'buttons/btn_skill_flame', 50, 'bottom-right', 150, 96, 50)
  slot('skill_b', 2, 'buttons/btn_skill_frost', 50, 'bottom-right', 118, 146, 50)
  slot('skill_c', 3, 'buttons/btn_skill_soul', 50, 'bottom-right', 62, 150, 50)
  slot('skill_d', 4, 'buttons/btn_skill_bolt', 50, 'bottom-right', 162, 36, 50)
  slot('slot_1', 5, 'buttons/btn_slot_1', 36, 'bottom-right', 12, 224, 36)
  slot('slot_2', 6, 'buttons/btn_slot_2', 36, 'bottom-right', 12, 176, 36)
  slot('slot_3', 7, 'buttons/btn_slot_3', 36, 'bottom-right', 12, 128, 36)
  slot('slot_4', 8, 'buttons/btn_slot_4', 36, 'bottom-right', 12, 80, 36)

  button('dodge', 'buttons/btn_dodge', 'bottom-right', 12, 32, 44, 44, followTarget)
  button('target', 'buttons/btn_target', 'bottom-right', 120, 4, 34, 34, nextTarget)
  local ctrl = button('ctrl', 'buttons/btn_ctrl', 'bottom-right', 68, 4, 34, 34, function(self)
    turnMode = not turnMode
    self:setOpacity(turnMode and 1 or 0.8)
    self.asset = turnMode and 'buttons/btn_ctrl_pressed' or 'buttons/btn_ctrl'
    self:setImageSource(P(self.asset .. '.png'))
  end)
  ctrl:setOpacity(0.8)
  button('attack', 'buttons/btn_attack', 'bottom-right', 62, 40, 78, 78, attackNearest)

  buildBag()
  hud:hide()
end

local function onRefresh()
  refreshEvent = scheduleEvent(onRefresh, 250)
  if not hud or not hud:isVisible() then return end
  refreshSlots()
  refreshBars()
end

local function phoneLayout()
  if not hud then
    -- built on first login, when the screen size is known
    if not try('hud', buildHud) then hud = nil; return end
  end
  hidePcInterface()
  applyCamera()
  restyleJoystick()
  hud:show()
  root:raise()
  refreshSlots()
  refreshBars()
end

local function onGameStart()
  if not root then return end
  -- run after the game screen has finished its own setup, then once more to be sure
  scheduleEvent(phoneLayout, 800)
  scheduleEvent(phoneLayout, 3000)
end

local function onGameEnd()
  if not root then return end
  if panel then panel:hide() end
  if bag then bag:hide() end
  if hud then hud:hide() end
  if modules.client_topmenu and modules.client_topmenu.show then try('topmenu', modules.client_topmenu.show) end
end

local function onContainerChange() if bag and bag:isVisible() then scheduleEvent(refreshBag, 50) end end

function init()
  if not g_platform.isMobile() then return end

  root = g_ui.displayUI('mobile')
  panel = root:getChildById('panel')

  for _, entry in ipairs(ENTRIES) do
    local name, targets = entry[1], entry[2]
    local b = g_ui.createWidget('Button', panel)
    b:setText(name)
    b.onClick = function()
      panel:hide()
      if targets then openFirst(name, targets) end
    end
  end

  connect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  connect(Container, { onOpen = onContainerChange, onClose = onContainerChange, onAddItem = onContainerChange,
                       onRemoveItem = onContainerChange, onUpdateItem = onContainerChange })
  refreshEvent = scheduleEvent(onRefresh, 250)
  if g_game.isOnline() then onGameStart() end
end

function terminate()
  if not root then return end
  disconnect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  disconnect(Container, { onOpen = onContainerChange, onClose = onContainerChange, onAddItem = onContainerChange,
                          onRemoveItem = onContainerChange, onUpdateItem = onContainerChange })
  if refreshEvent then removeEvent(refreshEvent) end
  root:destroy()
  root, hud, panel, bag = nil, nil, nil, nil
  widgets, slotButtons = {}, {}
end
