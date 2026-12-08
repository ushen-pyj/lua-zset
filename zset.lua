local core = require "zset.core"

local INSERTED = core.INSERTED
local UPDATED = core.UPDATED
local UNCHANGED = core.UNCHANGED
local REJECTED = core.REJECTED

local Zset = {}
local Zset_mt = {
    __index = Zset,
    __len = function(self)
        return self._core:len()
    end,
    __metatable = "protected",
}

local function check_listener(fn, name)
    if fn ~= nil and type(fn) ~= "function" then
        error(name .. " must be a function or nil", 3)
    end
end

function Zset:set_listener(on_set, on_del)
    check_listener(on_set, "on_set")
    check_listener(on_del, "on_del")
    self._on_set = on_set
    self._on_del = on_del
end

function Zset:update(key, data, ...)
    local prev = self._data[key]
    local action, evicted = self._core:update(key, ...)
    if action == REJECTED then
        return false, action, nil
    end

    -- 先同步提交全部内部状态，再触发外部回调（回调内可安全 yield 或重入）。
    local evicted_data
    if evicted ~= nil then
        evicted_data = self._data[evicted]
        self._data[evicted] = nil
    end
    self._data[key] = data

    local on_del = self._on_del
    if evicted ~= nil and on_del then
        on_del(evicted, evicted_data, "evict")
    end
    local on_set = self._on_set
    if on_set and (action ~= UNCHANGED or data ~= prev) then
        on_set(key, data, prev, action == INSERTED)
    end
    return true, action, evicted
end

function Zset:update_if_better(key, data, ...)
    local prev = self._data[key]
    local action, evicted = self._core:update_if_better(key, ...)
    if action == REJECTED or action == UNCHANGED then
        return false, action, nil
    end

    local evicted_data
    if evicted ~= nil then
        evicted_data = self._data[evicted]
        self._data[evicted] = nil
    end
    self._data[key] = data

    local on_del = self._on_del
    if evicted ~= nil and on_del then
        on_del(evicted, evicted_data, "evict")
    end
    local on_set = self._on_set
    if on_set then
        on_set(key, data, prev, action == INSERTED)
    end
    return true, action, evicted
end

function Zset:restore(key, data, ...)
    local action, evicted = self._core:update(key, ...)
    if action == REJECTED then
        return false, action, nil
    end
    if evicted ~= nil then
        self._data[evicted] = nil
    end
    self._data[key] = data
    return true, action, evicted
end

function Zset:delete(key)
    if not self._core:delete(key) then
        return false
    end
    local old_data = self._data[key]
    self._data[key] = nil
    local on_del = self._on_del
    if on_del then
        on_del(key, old_data, "remove")
    end
    return true
end

function Zset:getscore(key)
    return self._core:getscore(key)
end

function Zset:getdata(key)
    return self._data[key]
end

function Zset:rank(key)
    return self._core:rank(key)
end

function Zset:range(start, stop)
    local res = self._core:range(start, stop)
    local data_map = self._data
    for i = 1, #res do
        local entry = res[i]
        entry.data = data_map[entry.key]
    end
    return res
end

function Zset:len()
    return self._core:len()
end

function Zset:dims()
    return self._core:dims()
end

function Zset:clear()
    self._core:clear()
    self._data = {}
end

local M = {
    INSERTED = INSERTED,
    UPDATED = UPDATED,
    UNCHANGED = UNCHANGED,
    REJECTED = REJECTED,
}

function M.create(max_length, order, opts)
    local on_set, on_del
    if opts ~= nil then
        if type(opts) ~= "table" then
            error("opts must be a table or nil", 2)
        end
        for k, v in pairs(opts) do
            if k == "on_set" then
                check_listener(v, "on_set")
                on_set = v
            elseif k == "on_del" then
                check_listener(v, "on_del")
                on_del = v
            else
                error("unexpected option: " .. tostring(k), 2)
            end
        end
    end

    local c = core.create(max_length, order)
    return setmetatable({
        _core = c,
        _data = {},
        _on_set = on_set,
        _on_del = on_del,
    }, Zset_mt)
end

return M
