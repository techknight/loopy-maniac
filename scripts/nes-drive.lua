-- Drive the NES original far enough to record it, for scripts/capture-nes.ps1.
--
-- The game boots into its logos and intro on its own, so the title music needs
-- nobody. Everything past that needs the character-select screen answered, and
-- anything worth listening to needs the CD player switched off first: every kid
-- starts carrying one, turning it on loops that kid's theme under the whole
-- game, and this port removes the item and all seven themes outright. A
-- reference recording with a theme playing is a reference for a different game.
--
-- Working this interface took a dozen runs. What it cost, so nobody pays twice:
--
--   * The cursor is at RAM 0x0207 (x) and 0x0204 (y), in screen pixels, clamped
--     to x 16..239 and y 35..222. Steering by reading it beats counting frames
--     of D-pad, because the speed ramps and a frame count is only right for the
--     distance it was measured over. Found by parking the cursor in each corner
--     and diffing all 2 KB of RAM.
--   * A is the click, and it must be held for exactly ONE frame. Three frames
--     is three clicks: the first runs the sentence and the rest run it again
--     with the verb already reset to GO TO, which looks exactly like the click
--     having failed.
--   * Select cycles the verb, but only through GO TO, GET, USE and OPEN. TURN
--     OFF is not in that list and has to be clicked in the grid.
--   * A verb is hit-testable on its FIRST GLYPH only. The names are padded to a
--     fixed width and the padding is not part of the box, so x=180 selects TURN
--     OFF while x=200, in the middle of the word, does nothing at all.
--   * Fourth verb column rows: NEW KID y=180, TURN ON y=188, TURN OFF y=196.
--     The carried item's box is y 214..218, x 12..64.
--
-- Switching kids restarts the incoming kid's theme (the NES script starts it
-- from the CD player's own state, not from who is carrying it), so a route that
-- changes kid has to switch that kid's player off too.

local CFG = {
  -- Frame to start answering the select screen. The intro music ends about
  -- 5250 and the screen is up well before that.
  select_frame = 5500,
  -- Frame by which the arrival cutscene has handed control back.
  play_frame = 14300,
  -- Turn the current kid's CD player off once the game is interactive.
  silence_cd = true,
  shots = nil,   -- directory for screenshots, or nil
  log = "G:/LoopyManiac/ref/bizhawk/nes-drive.txt",
}

local out = CFG.log and io.open(CFG.log, "w") or nil
local function say(s) if out then out:write(s .. "\n"); out:flush() end end
local function shot(n) if CFG.shots then client.screenshot(CFG.shots .. n .. ".png") end end

memory.usememorydomain("RAM")
local CX, CY = 0x0207, 0x0204

local function wait(n) for _ = 1, n do emu.frameadvance() end end

local function moveTo(tx, ty)
  for _ = 1, 900 do
    local x, y = memory.readbyte(CX), memory.readbyte(CY)
    if math.abs(x - tx) <= 1 and math.abs(y - ty) <= 1 then break end
    local b = {}
    if x < tx - 1 then b.Right = true elseif x > tx + 1 then b.Left = true end
    if y < ty - 1 then b.Down = true elseif y > ty + 1 then b.Up = true end
    joypad.set(b, 1); emu.frameadvance()
  end
  wait(8)
end

local function click(tx, ty, settle)
  moveTo(tx, ty)
  joypad.set({ A = true }, 1)
  emu.frameadvance()
  wait(settle or 45)
end

-- Character select: Dave is fixed, the game wants two more, then START.
while emu.framecount() < CFG.select_frame do emu.frameadvance() end
shot("00-select")
click(66, 148)    -- second portrait
click(98, 148)    -- third portrait
click(225, 105)   -- START
say("party chosen, started at frame " .. emu.framecount())

while emu.framecount() < CFG.play_frame do emu.frameadvance() end
shot("01-interactive")

if CFG.silence_cd then
  click(180, 196)        -- TURN OFF
  click(24, 216, 150)    -- ...the CD player
  say("CD player off at frame " .. emu.framecount())
  shot("02-cd-off")
end

-- Hold still and let the dump run to --dump-length.
while true do emu.frameadvance() end
