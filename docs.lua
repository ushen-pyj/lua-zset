---@meta zset

---基于跳表实现的 64 位整数有序集合，支持 1~8 维复合排序键。
---底层直接按配置的逻辑名次从头到尾维护（第 1 名在头部，淘汰永远从尾部进行）：
--- - 单维简写：`false` / `0` / `nil` 等价于 `{ 1, key_dir = 1 }`；`true` / 非 `0` 整数等价于 `{ -1, key_dir = -1 }`。
--- - 多维规格表：`{ dir1, dir2, ..., key_dir = dir }`，每维可独立指定升序（`1`）或降序（`-1`），`key_dir` 省略时默认为 `1`（同分时小 key 靠前）。

---@alias ZsetDir 1|-1

---@class ZsetOrderSpec
---@field [integer] ZsetDir 各分值维度的排序方向（从 1 开始连续，最多 8 维）
---@field key_dir? ZsetDir 所有分值维度相等时按 key 决胜的方向，默认 `1`（升序）

---@class ZsetRangeEntry
---@field key integer 元素唯一 64 位整数 ID
---@field score integer 第 1 维 64 位整数分值
---@field scores? integer[] 多维模式（`dims() > 1`）下的完整分值数组；单维模式下为 `nil`
---@field rank integer 1-based 名次

---@class Zset
local Zset = {}

---插入或更新元素分值。
---需传入与创建时维度数 `dims()` 一致的 64 位整数分值。
---仅当设置 `max_length > 0` 且本次操作触发淘汰时返回被淘汰的 key 数组；未触发淘汰返回 `nil`。
---@param key integer 元素唯一 64 位整数 ID
---@param score integer 第 1 维 64 位整数分值
---@param ... integer 其余维度的 64 位整数分值
---@return integer[]|nil 被淘汰的 key 列表；未触发淘汰时为 `nil`
function Zset:update(key, score, ...) end

---仅当元素不存在、或新分值按当前排序规则严格优于已有分值时才插入或更新（适用于保留历史最好成绩场景）。
---若集合已满且新元素直接被预淘汰，返回 `false, { key }`。
---@param key integer 元素唯一 64 位整数 ID
---@param score integer 第 1 维 64 位整数分值
---@param ... integer 其余维度的 64 位整数分值
---@return boolean updated 是否成功写入或更新
---@return integer[]|nil evicted 被淘汰的 key 列表；未触发淘汰时为 `nil`
function Zset:update_if_better(key, score, ...) end

---获取元素各维分值（多返回值 `s1, s2, ...`）；不存在返回 `nil`。
---@param key integer
---@return integer|nil ...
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

---返回当前集合的分值维度数（1~8）。
---@return integer
function Zset:dims() end

---清空全部元素，保留 `max_length` 与排序配置。
function Zset:clear() end

---@class zset
local zset = {}

---创建一个有序集合实例。
---@param max_length? integer 最大元素数量，默认 `0`（不限制）
---@param order? boolean|integer|ZsetOrderSpec 排序方式：省略/`false`/`0` 为单维升序；`true`/非 `0` 整数为单维降序（同分大 key 靠前）；传 table 为 1~8 维复合排序规格
---@return Zset
function zset.create(max_length, order) end

return zset
