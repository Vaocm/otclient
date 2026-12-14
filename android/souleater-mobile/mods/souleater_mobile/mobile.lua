-- Soul Eater phone menu.
-- Only packed into the Android test APK (android/souleater-mobile in the client fork).
-- The PC client never gets this file, and it does nothing unless the game runs on a phone.

local root
local menuButton
local panel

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

local function openFirst(name, targets)
  for _, target in ipairs(targets) do
    local mod = modules[target[1]]
    local fn = mod and mod[target[2]]
    if type(fn) == 'function' then
      local ok, err = pcall(fn)
      if not ok then log(name .. ': ' .. tostring(err)) end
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

local function onGameStart()
  if not root then return end
  root:raise()
  menuButton:show()
end

local function onGameEnd()
  if not root then return end
  hidePanel()
  menuButton:hide()
end

function init()
  if not g_platform.isMobile() then return end

  root = g_ui.displayUI('mobile')
  menuButton = root:getChildById('menuButton')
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

  connect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  if g_game.isOnline() then onGameStart() end
end

function terminate()
  if not root then return end
  disconnect(g_game, { onGameStart = onGameStart, onGameEnd = onGameEnd })
  root:destroy()
  root = nil
  menuButton = nil
  panel = nil
end
