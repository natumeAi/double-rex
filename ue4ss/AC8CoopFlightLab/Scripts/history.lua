-- Engine-independent delayed flight history. Positions stay in Unreal units.
local M = {}
local axes = { "x", "y", "z", "pitch", "yaw", "roll" }
local function finite(value)
    return type(value) == "number" and value == value and math.abs(value) < math.huge
end
local function angle(a, b, fraction)
    return (a + ((b - a + 180) % 360 - 180) * fraction + 180) % 360 - 180
end

function M.new(delay, forward, right)
    assert(finite(delay) and delay > 0 and delay <= 1)
    assert(finite(forward) and finite(right))
    local samples = {}
    local history = {}
    function history:reset() samples = {} end
    function history:push(time, pose)
        assert(finite(time), "non-finite game time")
        local sample = { time = time }
        for _, key in ipairs(axes) do
            assert(finite(pose[key]), "non-finite pose axis: " .. key)
            sample[key] = pose[key]
        end
        local last = samples[#samples]
        if last and time == last.time then return false end
        -- A restart or a long discontinuity must not interpolate across two timelines.
        if last and (time < last.time or time - last.time > 1) then samples = {} end
        samples[#samples + 1] = sample
        if #samples > 128 then table.remove(samples, 1) end
        return true
    end
    function history:at(now)
        assert(finite(now), "non-finite game time")
        local target = now - delay
        if #samples < 2 or target < samples[1].time or target > samples[#samples].time then return nil end
        for index = 2, #samples do
            local after, before = samples[index], samples[index - 1]
            if after.time >= target then
                local fraction = (target - before.time) / (after.time - before.time)
                local pose = {}
                for _, key in ipairs({ "x", "y", "z" }) do
                    pose[key] = before[key] + (after[key] - before[key]) * fraction
                end
                for _, key in ipairs({ "pitch", "yaw", "roll" }) do
                    pose[key] = angle(before[key], after[key], fraction)
                end
                local heading = math.rad(pose.yaw)
                pose.x = pose.x + math.cos(heading) * forward - math.sin(heading) * right
                pose.y = pose.y + math.sin(heading) * forward + math.cos(heading) * right
                return pose
            end
        end
    end
    return history
end
return M
