-- SPDX-License-Identifier: GPL-2.0-or-later
-- Touch controls for the video Cornerstone plays in mpv: Close, Play/Pause, a
-- seek bar and a volume bar. They show on a touch and fade out again.

local assdraw = require 'mp.assdraw'

local SHOW_SECONDS = 4
local FADE_STEP = 51

-- Debugging: while DEBUG_SWITCH exists, touches and what mpv does with them
-- are written to DEBUG_LOG. Checked once, when a video player starts.
local DEBUG_SWITCH = '/storage/.config/cornerstone/overlay-debug'
local DEBUG_LOG = '/tmp/cornerstone-overlay.log'
local debug_file
do
    local switch = io.open(DEBUG_SWITCH)
    if switch then
        switch:close()
        debug_file = io.open(DEBUG_LOG, 'a')
    end
end

local function state()
    return string.format('pos=%s dur=%s seeking=%s pause=%s cache-pause=%s core-idle=%s cached=%s',
        tostring(mp.get_property_number('time-pos')), tostring(mp.get_property_number('duration')),
        tostring(mp.get_property_bool('seeking')), tostring(mp.get_property_bool('pause')),
        tostring(mp.get_property_bool('paused-for-cache')), tostring(mp.get_property_bool('core-idle')),
        tostring(mp.get_property_number('demuxer-cache-duration')))
end

local function log(...)
    if debug_file then
        debug_file:write(string.format('%9.3f ', mp.get_time()), string.format(...), '\n')
        debug_file:flush()
    end
end

local overlay = mp.create_osd_overlay('ass-events')
-- 0 is fully shown, 255 hidden.
local alpha = 255
local drag, seek_to
-- Where the last seek was sent and when. Until mpv has caught up, the bar shows
-- this, not the old position mpv still reports while it fetches the new spot.
local sought, sought_at
local hide_timer, fade_timer, tick

local function layout()
    local w, h = mp.get_osd_size()
    if not w or w <= 0 or h <= 0 then
        return nil
    end
    local u = math.floor(h / 9)
    local m = math.floor(u / 3)
    return {
        w = w, h = h, u = u, m = m,
        close = { x0 = m, y0 = m, x1 = m + 3 * u, y1 = m + u },
        volume = { x0 = w - m - 5 * u, y0 = m + u * 0.3, x1 = w - m, y1 = m + u * 0.7 },
        pause = { x0 = m, y0 = h - m - u, x1 = m + 3 * u, y1 = h - m },
        seek = { x0 = 2 * m + 3 * u, y0 = h - m - u * 0.7, x1 = w - m, y1 = h - m - u * 0.3 },
    }
end

local function inside(r, x, y, grow)
    grow = grow or 0
    return x >= r.x0 - grow and x <= r.x1 + grow and y >= r.y0 - grow and y <= r.y1 + grow
end

local function fraction(r, x)
    return math.max(0, math.min(1, (x - r.x0) / (r.x1 - r.x0)))
end

local function clock(seconds)
    seconds = math.max(0, math.floor(seconds or 0))
    if seconds >= 3600 then
        return string.format('%d:%02d:%02d', math.floor(seconds / 3600), math.floor(seconds / 60) % 60, seconds % 60)
    end
    return string.format('%d:%02d', math.floor(seconds / 60), seconds % 60)
end

-- Fades with the rest but never goes more solid than `least`.
local function faded(least)
    return string.format('%02X', math.floor(least + (255 - least) * alpha / 255))
end

local function box(ass, r, colour, least)
    ass:new_event()
    ass:pos(0, 0)
    ass:append(string.format('{\\an7\\bord0\\shad0\\1c&H%s&\\1a&H%s&}', colour, faded(least)))
    ass:draw_start()
    ass:rect_cw(r.x0, r.y0, r.x1, r.y1)
    ass:draw_stop()
end

local function label(ass, x, y, an, size, text)
    ass:new_event()
    ass:pos(x, y)
    ass:an(an)
    ass:append(string.format('{\\fs%d\\bord2\\shad0\\1c&HFFFFFF&\\3c&H000000&\\1a&H%s&\\3a&H%s&}%s',
        size, faded(0), faded(0), text))
end

local function bar(ass, r, filled)
    box(ass, r, '2E2B2B', 80)
    box(ass, { x0 = r.x0, y0 = r.y0, x1 = r.x0 + (r.x1 - r.x0) * filled, y1 = r.y1 }, '3C41B5', 0)
end

local function render()
    local L = layout()
    if not L or alpha >= 255 then
        overlay:remove()
        return
    end
    local ass = assdraw.ass_new()
    local size = math.floor(L.u * 0.5)
    local duration = mp.get_property_number('duration', 0)
    local position = mp.get_property_number('time-pos', 0)
    local played = duration > 0 and position / duration or 0
    if sought and mp.get_time() - sought_at > 0.5 and not mp.get_property_bool('seeking') then
        sought = nil
    end
    local target = drag == 'seek' and seek_to or sought
    if target then
        played = target
        position = target * duration
    end
    local volume = mp.get_property_number('volume', 100)

    box(ass, L.close, '2E2B2B', 80)
    label(ass, (L.close.x0 + L.close.x1) / 2, (L.close.y0 + L.close.y1) / 2, 5, size, 'Close')
    box(ass, L.pause, '2E2B2B', 80)
    label(ass, (L.pause.x0 + L.pause.x1) / 2, (L.pause.y0 + L.pause.y1) / 2, 5, size,
        mp.get_property_bool('pause') and 'Play' or 'Pause')
    bar(ass, L.seek, math.max(0, math.min(1, played)))
    label(ass, L.seek.x1, L.seek.y0 - L.m / 2, 3, size, clock(position) .. ' / ' .. clock(duration))
    bar(ass, L.volume, math.max(0, math.min(1, volume / 100)))
    label(ass, L.volume.x0 - L.m, (L.volume.y0 + L.volume.y1) / 2, 6, size,
        string.format('Volume %d%%', math.floor(volume + 0.5)))

    overlay.res_x = L.w
    overlay.res_y = L.h
    overlay.data = ass.text
    overlay:update()
end

local function stop_timers()
    if hide_timer then hide_timer:kill() end
    if fade_timer then fade_timer:kill() end
    hide_timer, fade_timer = nil, nil
end

local function hide()
    stop_timers()
    alpha = 255
    tick:stop()
    render()
end

local show

local function fade()
    hide_timer = nil
    if drag then
        show()
        return
    end
    fade_timer = mp.add_periodic_timer(0.05, function()
        alpha = alpha + FADE_STEP
        if alpha >= 255 then
            hide()
        else
            render()
        end
    end)
end

show = function()
    stop_timers()
    alpha = 0
    hide_timer = mp.add_timeout(SHOW_SECONDS, fade)
    tick:resume()
    render()
end

local function seek(to)
    if to == sought then
        return
    end
    sought, sought_at = to, mp.get_time()
    log('SEEK to %.1f%% (%.1fs)  before: %s', to * 100, to * mp.get_property_number('duration', 0), state())
    local ok, err = mp.commandv('seek', string.format('%.3f', to * 100), 'absolute-percent')
    log('SEEK sent ok=%s err=%s', tostring(ok), tostring(err))
    if debug_file then
        -- Follow what mpv does for the next few seconds.
        local left = 24
        local follow
        follow = mp.add_periodic_timer(0.25, function()
            log('  after seek: %s', state())
            left = left - 1
            if left <= 0 then follow:kill() end
        end)
    end
end

local function drag_to(L, x)
    if drag == 'seek' then
        seek_to = fraction(L.seek, x)
    elseif drag == 'volume' then
        mp.set_property_number('volume', math.floor(fraction(L.volume, x) * 100 + 0.5))
    end
    render()
end

local function on_touch(event)
    local L = layout()
    if not L then
        return
    end
    local x, y = mp.get_mouse_pos()
    log('TOUCH %s%s at %d,%d  shown=%s drag=%s  on: %s', event.event, event.canceled and ' (canceled)' or '',
        x, y, tostring(alpha == 0), tostring(drag),
        inside(L.close, x, y) and 'close' or inside(L.pause, x, y) and 'pause'
        or inside(L.seek, x, y, L.u * 0.4) and string.format('seek bar %.1f%%', fraction(L.seek, x) * 100)
        or inside(L.volume, x, y, L.u * 0.4) and 'volume' or 'video')
    if event.event == 'down' then
        -- Cornerstone can't see touches on this window; this lets it wake the screen.
        mp.commandv('script-message', 'cornerstone-touch')
        if alpha > 0 then
            -- The first touch only brings the controls up.
            show()
            return
        end
        if inside(L.close, x, y) then
            mp.command('stop')
            return
        elseif inside(L.pause, x, y) then
            mp.command('cycle pause')
        elseif inside(L.seek, x, y, L.u * 0.4) then
            drag = 'seek'
            drag_to(L, x)
            -- Jump on the touch itself; a drag seeks again where it ends.
            seek(seek_to)
        elseif inside(L.volume, x, y, L.u * 0.4) then
            drag = 'volume'
            drag_to(L, x)
        else
            hide()
            return
        end
        show()
    elseif event.event == 'up' then
        if drag == 'seek' and seek_to then
            seek(seek_to)
        end
        local was_dragging = drag
        drag, seek_to = nil, nil
        if was_dragging then
            show()
        end
    end
end

tick = mp.add_periodic_timer(0.5, render)
tick:stop()

mp.add_forced_key_binding('MBTN_LEFT', 'cornerstone-touch', on_touch, { complex = true })
mp.observe_property('mouse-pos', 'native', function(_, pos)
    local L = layout()
    if drag and pos and L then
        log('MOVE to %d,%d while dragging %s', pos.x, pos.y, drag)
        drag_to(L, pos.x)
    end
end)
mp.observe_property('pause', 'bool', function() if alpha < 255 then render() end end)
mp.observe_property('osd-dimensions', 'native', function() if alpha < 255 then render() end end)
-- Show the controls for a moment when a video starts, so they can be found.
mp.register_event('file-loaded', function()
    drag, seek_to, sought = nil, nil, nil
    show()
end)
mp.register_event('end-file', hide)

if debug_file then
    log('--- overlay loaded, mpv %s', tostring(mp.get_property('mpv-version')))
    mp.register_event('file-loaded', function()
        log('FILE loaded: seekable=%s partially-seekable=%s network=%s format=%s video=%s  %s',
            tostring(mp.get_property_bool('seekable')), tostring(mp.get_property_bool('partially-seekable')),
            tostring(mp.get_property_bool('demuxer-via-network')), tostring(mp.get_property('file-format')),
            tostring(mp.get_property('video-format')), state())
    end)
    mp.register_event('seek', function() log('EVENT seek started: %s', state()) end)
    mp.register_event('playback-restart', function() log('EVENT playback-restart: %s', state()) end)
    mp.observe_property('seeking', 'bool', function(_, v) log('seeking -> %s', tostring(v)) end)
    mp.observe_property('paused-for-cache', 'bool', function(_, v) log('paused-for-cache -> %s', tostring(v)) end)
    mp.observe_property('touch-pos', 'native', function(_, v) log('touch points: %d', v and #v or 0) end)
end
