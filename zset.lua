local core = require "zset.core"
local math_type = math.type

---@alias zset.Dir 1|-1
---@alias zset.Action 1|2|3|4
---@alias zset.DelReason "evict"|"remove"
---@alias zset.OnSet fun(key: integer, data: any, prev_data: any, is_new: boolean)
---@alias zset.OnDel fun(key: integer, data: any, reason: zset.DelReason)

---@class zset.OrderSpec
---@field [integer] zset.Dir 各分值维度的排序方向（从 1 开始连续，最多 8 维；`1` 升序，`-1` 降序）
---@field key_dir? zset.Dir 所有分值维度相等时按 key 决胜的方向，默认 `1`（升序）

---@class zset.RangeEntry
---@field key integer 元素唯一 64 位整数 ID
---@field score integer 第 1 维 64 位整数分值
---@field scores? integer[] 多维模式（`dims() > 1`）下的完整分值数组；单维模式下为 `nil`
---@field rank integer 1-based 名次
---@field data any 该元素关联的业务数据（无附加数据时为 `nil`）

---@class zset.CreateOpts
---@field on_set? zset.OnSet 新上榜（`is_new = true`）或在榜更新（`is_new = false`）回调
---@field on_del? zset.OnDel 下榜回调，`reason` 为 `"evict"`（被挤下榜）或 `"remove"`（主动删除）

---@type 1
local INSERTED = core.INSERTED
---@type 2
local UPDATED = core.UPDATED
---@type 3
local UNCHANGED = core.UNCHANGED
---@type 4
local REJECTED = core.REJECTED

---@class zset.Zset
---@field private _core table 底层 `zset.core` 实例
---@field private _data table<integer, any> `key -> 业务数据` 映射表
---@field private _on_set? zset.OnSet 上榜/更新事件回调
---@field private _on_del? zset.OnDel 下榜事件回调
---@operator len: integer
local Zset = {}
local Zset_mt = {
    __index = Zset,
    ---返回当前元素数量（供 `#zs` 调用）。
    ---@param self zset.Zset
    ---@return integer
    __len = function(self)
        return self._core:len()
    end,
    __metatable = "protected",
}

---绑定或解绑事件回调（传 `nil` 解绑对应回调）。
---@param on_set? zset.OnSet 新上榜（`is_new = true`）或在榜更新（`is_new = false`）回调
---@param on_del? zset.OnDel 下榜回调，`reason` 为 `"evict"`（被挤下榜）或 `"remove"`（主动删除）
function Zset:set_listener(on_set, on_del)
    assert(on_set == nil or type(on_set) == "function", "on_set must be a function or nil")
    assert(on_del == nil or type(on_del) == "function", "on_del must be a function or nil")
    self._on_set = on_set
    self._on_del = on_del
end

---插入或更新元素（托管 `data` 并在状态提交后分发事件，回调内可安全 `yield` 或重入）。
---若触发满榜淘汰，先触发 `on_del(evicted, evicted_data, "evict")`，再触发 `on_set`。
---若分值 `UNCHANGED` 但 `data ~= prev`，仍会更新 `data` 并触发 `on_set(key, data, prev, false)`。
---@param key integer 元素唯一 64 位整数 ID
---@param data any 关联的业务数据（无附加数据时传 `nil`）
---@param ... integer 各维度 64 位整数分值（个数须与 `dims()` 一致）
---@return boolean ok 是否留在榜中（`action ~= REJECTED`）
---@return zset.Action action `INSERTED` | `UPDATED` | `UNCHANGED` | `REJECTED`
---@return integer|nil evicted 仅当 `action == INSERTED` 且挤掉原末尾元素时返回被挤掉的 key
function Zset:update(key, data, ...)
    local prev = self._data[key]
    local action, evicted = self._core:update(key, ...)
    if action == REJECTED then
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
    if on_set and (action ~= UNCHANGED or data ~= prev) then
        on_set(key, data, prev, action == INSERTED)
    end
    return true, action, evicted
end

---仅当元素不存在、或新分值严格优于已有分值时写入并触发事件（保留历史最好成绩）。
---未更优（`UNCHANGED`）或满榜未入榜（`REJECTED`）时不覆盖旧 `data`、不触发回调。
---@param key integer 元素唯一 64 位整数 ID
---@param data any 关联的业务数据（无附加数据时传 `nil`）
---@param ... integer 各维度 64 位整数分值（个数须与 `dims()` 一致）
---@return boolean changed 是否实际新上榜或刷新了更优分值
---@return zset.Action action `INSERTED` | `UPDATED` | `UNCHANGED` | `REJECTED`
---@return integer|nil evicted 仅当 `action == INSERTED` 且挤掉原末尾元素时返回被挤掉的 key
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

---无事件恢复写入（用于存盘加载/重放，不触发 `on_set` 与 `on_del`）。
---@param key integer 元素唯一 64 位整数 ID
---@param data any 关联的业务数据（无附加数据时传 `nil`）
---@param ... integer 各维度 64 位整数分值（个数须与 `dims()` 一致）
---@return boolean ok 是否留在榜中（`action ~= REJECTED`）
---@return zset.Action action `INSERTED` | `UPDATED` | `UNCHANGED` | `REJECTED`
---@return integer|nil evicted 仅当 `action == INSERTED` 且挤掉原末尾元素时返回被挤掉的 key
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

---删除元素；若原在榜则清理 `data` 并触发 `on_del(key, old_data, "remove")`。
---@param key integer 元素唯一 64 位整数 ID
---@return boolean deleted 元素原是否在榜并成功删除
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

---判断元素是否在榜（可区分“在榜但 `data == nil`”与“不在榜”）。
---@param key integer 元素唯一 64 位整数 ID
---@return boolean
function Zset:has(key)
    return self._core:has(key)
end

---获取元素各维分值（多返回值 `s1, s2, ...`）；不存在返回 `nil`。
---@param key integer 元素唯一 64 位整数 ID
---@return integer|nil ... 各维度 64 位整数分值，不存在时返回 `nil`
function Zset:getscore(key)
    return self._core:getscore(key)
end

---获取元素关联的业务数据；不存在或未设置数据时返回 `nil`。
---@param key integer 元素唯一 64 位整数 ID
---@return any
function Zset:getdata(key)
    assert(math_type(key) == "integer", "key must be an integer")
    return self._data[key]
end

---仅更新已在榜元素的关联业务数据，不改动分值与名次。
---若 `data ~= prev`，先提交状态再触发 `on_set(key, data, prev, false)`（回调内可安全 `yield` 或重入）。
---元素不在榜时返回 `false`，不写入数据也不触发回调。
---@param key integer 元素唯一 64 位整数 ID
---@param data any 新的业务数据（可为 `nil`）
---@return boolean ok 元素是否在榜
function Zset:setdata(key, data)
    if not self._core:has(key) then
        return false
    end
    local prev = self._data[key]
    if data == prev then
        return true
    end
    self._data[key] = data
    local on_set = self._on_set
    if on_set then
        on_set(key, data, prev, false)
    end
    return true
end

---获取元素 1-based 名次（第 1 名为 `1`）；不存在返回 `nil`。
---@param key integer 元素唯一 64 位整数 ID
---@return integer|nil
function Zset:rank(key)
    return self._core:rank(key)
end

---按 0-based 闭区间 `[start, stop]` 查询范围元素（支持负数索引，语义同 Redis `ZRANGE`），条目附带 `data` 字段。
---@param start integer 0-based 起始下标（支持负数，如 `-1` 表示最后一名）
---@param stop integer 0-based 结束下标（闭区间，支持负数）
---@return zset.RangeEntry[]
function Zset:range(start, stop)
    ---@type zset.RangeEntry[]
    local res = self._core:range(start, stop)
    local data_map = self._data
    for i = 1, #res do
        local entry = res[i]
        entry.data = data_map[entry.key]
    end
    return res
end

---按 0-based 闭区间 `[start, stop]` 仅返回按名次排列的 key 数组（零逐项临时表分配）。
---省略参数时默认返回全榜（`0, -1`）。
---@param start? integer 0-based 起始下标，默认 `0`（支持负数）
---@param stop? integer 0-based 结束下标，默认 `-1`（闭区间，支持负数）
---@return integer[]
function Zset:range_keys(start, stop)
    return self._core:range_keys(start, stop)
end

---按 0-based 闭区间 `[start, stop]` 返回轻量快照迭代器，按名次依次产出 `key, data`。
---省略参数时默认遍历全榜（`0, -1`）；迭代基于 key 快照，遍历期间可安全 `yield` 或修改集合。
---@param start? integer 0-based 起始下标，默认 `0`（支持负数）
---@param stop? integer 0-based 结束下标，默认 `-1`（闭区间，支持负数）
---@return fun(): integer|nil, any
function Zset:iter(start, stop)
    local keys = self._core:range_keys(start, stop)
    local i = 0
    return function()
        i = i + 1
        local key = keys[i]
        if key ~= nil then
            return key, self._data[key]
        end
    end
end

---返回当前元素数量（同样支持 `#zs`）。
---@return integer
function Zset:len()
    return self._core:len()
end

---返回当前集合的分值维度数（1~8）。
---@return integer
function Zset:dims()
    return self._core:dims()
end

---清空全部元素与业务数据，保留 `max_length`、排序配置与事件回调（不触发 `on_del`）。
function Zset:clear()
    self._core:clear()
    self._data = {}
end

---@class zset.Module
---@field INSERTED 1 新上榜
---@field UPDATED 2 在榜且分值变化
---@field UNCHANGED 3 在榜且分值未变（或 `update_if_better` 未更优）
---@field REJECTED 4 满榜未入榜
local M = {
    INSERTED = INSERTED,
    UPDATED = UPDATED,
    UNCHANGED = UNCHANGED,
    REJECTED = REJECTED,
}

---创建一个有序集合实例。
---@param max_length? integer 最大元素数量，默认 `0`（不限制）
---@param order? boolean|integer|zset.OrderSpec 排序规则：省略/`false`/`0` 单维升序；`true`/非 `0` 整数单维降序（同分大 key 靠前）；表为 1~8 维复合排序规格
---@param opts? zset.CreateOpts 可选配置表，支持 `on_set` 与 `on_del` 事件回调
---@return zset.Zset
function M.create(max_length, order, opts)
    ---@type zset.OnSet|nil, zset.OnDel|nil
    local on_set, on_del
    if opts ~= nil then
        assert(type(opts) == "table", "opts must be a table or nil")
        for k, v in pairs(opts) do
            if k == "on_set" then
                assert(type(v) == "function", "on_set must be a function or nil")
                on_set = v
            elseif k == "on_del" then
                assert(type(v) == "function", "on_del must be a function or nil")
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
