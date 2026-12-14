-- Soul Eater phone menu and phone layout.
-- Only packed into the Android test APK (android/souleater-mobile in the client fork).
-- The PC client never gets this file, and it does nothing unless the game runs on a phone.

local root
local menuButton
local bagButton
local panel
local bagOpen = false

-- name on the button, then the windows to try in order: { module, function }
local ENTRIES = {
  { 'Store',            { { 'game_store', 'toggle' }, { 'game_shop', 'toggle' } } },
  { 'Starlight',        { { 'game_starlight', 'toggle' } } },
  { 'Pet',              { { 'game_emberkit', 'toggle' } } },
  { 'Wheel of Luck',    { { 'game_luckwheel', 'toggle' } } },
  { 'Prey',             { { 'game_prey', 'toggle' } } },
  { 'Wheel of Destiny', { { 'game_wheel', 'toggle' } } },
  { 'Inventory',        { { 'game_inventory', 'toggle' } } },
  { 'Battle List',      { { 'game_battle', 'toggle' } } },
  { 'Skills',           { { 'game_skills', 'toggle' } } },
  { 'Cyclopedia',       { { 'game_cyclopedia', 'toggle' } } },
  { 'Options',          { { 'client_options', 'toggle' } } },
  { 'Close',            nil },
}

local function log(msg)
  pcall(g_logger.warning, '[souleater_mobile] ' .. tostring(msg))
end

local function try(what, fn, ...)
  local ok, err = pcall(fn, ...)
  if not ok then log(what .. ': ' .. tostring(err)) end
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

local function hidePanel()
  if panel then panel:hide() end
end

local function togglePanel()
  if not panel then return end
  if panel:isVisible() then
    panel:hide()
  else
    panel:show()
    panel:raise()
  end
end

local function gameUi()
  return modules.game_interface
end

-- The right side (minimap, equipment, backpacks, VIP) as a drawer.
local function setBag(open)
  local gi = gameUi()
  if not gi then return end
  bagOpen = open
  for _, getter in ipairs({ 'getMainRightPanel', 'getRightPanel', 'getRightExtraPanel' }) do
    if type(gi[getter]) == 'function' then
      try(getter, function()
        local widget = gi[getter]()
        if widget then widget:setVisible(open) end
      end)
    end
  end
  if bagButton then bagButton:setText(open and 'Close' or 'Bag') end
end

-- Camera: the server sends 18 x 14 tiles around you. On a wide phone screen the PC
-- settings stretch the view to about 24 tiles across, so the edges went black while
-- walking. Keep the normal 15 x 11 view, centred; joystick and buttons sit beside it.
local function fixCamera()
  local gi = gameUi()
  local map = gi and gi.getMapPanel and gi.getMapPanel()
  if not map then return end
  try('camera', function()
    map:setKeepAspectRatio(true)
    map:setLimitVisibleRange(true)
    map:setZoom(11)
    map:setVisibleDimension({ width = 15, height = 11 })
  end)
end

local function phoneLayout()
  fixCamera()
  setBag(false)
  -- Chat closes into a chat button (same as the client's own phone chat button).
  if modules.game_console and modules.game_console.extendedViewHide then
    try('chat', modules.game_console.extendedViewHide, true)
  end
  -- One spell bar at the bottom, no side bars (only changes the phone's own settings).
  if modules.client_options and modules.client_options.setOption then
    for _, key in ipairs({ 'actionBarShowBottom2', 'actionBarShowBottom3', 'actionBarShowRight1',
                           'actionBarShowRight2', 'actionBarShowRight3', 'actionBarShowLeft1',
                           'actionBarShowLeft2', 'actionBarShowLeft3' }) do
      try(key, modules.client_options.setOption, key, false)
    end
  end
end

local function onGameStart()
  if not root then return end
  root:raise()
  menuButton:show()
  bagButton:show()
  -- Run after the game screen has finished its own setup.
  scheduleEvent(phoneLayout, 800)
  scheduleEvent(fixCamera, 3000)
end

local function onGameEnd()
  if not root then return end
  hidePanel()
  menuButton:hide()
  bagButton:hide()
end

function init()
  if not g_platform.isMobile() then return end

  root = g_ui.displayUI('mobile')
  menuButton = root:getChildById('menuButton')
  bagButton = root:getChildById('bagButton')
  panel = root:getChildById('panel')

  for _, entry in ipairs(ENTRIES) do
    local name, targets = entry[1], entry[2]
    local button = g_ui.createWidget('Button', panel)
    button:setText(name)
    button.onClick = function()
      hidePanel()
      if targets then openFirst(name, targets) end
    end
  end
  menuButton.onClick = togglePanel
  bagButton.onClick = function() setBag(not bagOpen) end

  connect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  if g_game.isOnline() then onGameStart() end
end

function terminate()
  if not root then return end
  disconnect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  root:destroy()
  root = nil
  menuButton = nil
  bagButton = nil
  panel = nil
end
