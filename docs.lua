---@meta zset

---基于跳表实现的 64 位整数有序集合。
---底层按 `(score 升序, key 升序)` 维护：
--- - `reverse = false`（升序）：score 越小越靠前，同分 key 越小越靠前。
--- - `reverse = true`（降序）：score 越大越靠前，同分 key 越大越靠前。

---@class ZsetRangeEntry
---@field key integer 元素唯一 64 位整数 ID
---@field score integer 元素 64 位整数分值
---@field rank integer 1-based 名次

---@class Zset
local Zset = {}

---插入或更新元素分值。
---仅当设置 `max_length > 0` 且本次操作触发淘汰时返回被淘汰的 key 数组；未触发淘汰返回 `nil`。
---@param key integer 元素唯一 64 位整数 ID
---@param score integer 元素 64 位整数分值
---@return integer[]|nil 被淘汰的 key 列表；未触发淘汰时为 `nil`
function Zset:update(key, score) end

---获取元素分值；不存在返回 `nil`。
---@param key integer
---@return integer|nil
function Zset:getscore(key) end

---获取元素 1-based 名次；不存在返回 `nil`。
---@param key integer
---@return integer|nil
function Zset:rank(key) end

---删除元素；返回元素原是否存在并成功删除。
---@param key integer
---@return boolean
function Zset:delete(key) end

---按 0-based 闭区间 `[start, stop]` 查询范围元素。
---支持负数索引（`-1` 表示最后一名，`-2` 表示倒数第二名，语义同 Redis `ZRANGE`）。
---@param start integer 0-based 起始下标（支持负数）
---@param stop integer 0-based 结束下标（支持负数）
---@return ZsetRangeEntry[]
function Zset:range(start, stop) end

---返回当前元素数量（同样支持 `#zs`）。
---@return integer
function Zset:len() end

---清空全部元素，保留 `max_length` 与 `reverse` 配置。
function Zset:clear() end

---@class zset
local zset = {}

---创建一个有序集合实例。
---@param max_length? integer 最大元素数量，默认 `0`（不限制）
---@param reverse? boolean|integer 是否降序，默认 `false`（升序）；`true` 或非 `0` 整数为降序
---@return Zset
function zset.create(max_length, reverse) end

return zset
