---@meta zset

---基于跳表实现的 64 位整数有序集合，采用 `zset.core`（C 算法核心）+ `zset`（Lua 业务封装）两层架构。
---底层直接按配置的逻辑名次从头到尾维护（第 1 名在头部，淘汰永远从尾部进行）：
--- - 单维简写：`false` / `0` / `nil` 等价于 `{ 1, key_dir = 1 }`；`true` / 非 `0` 整数等价于 `{ -1, key_dir = -1 }`。
--- - 多维规格表：`{ dir1, dir2, ..., key_dir = dir }`，每维可独立指定升序（`1`）或降序（`-1`），`key_dir` 省略时默认为 `1`（同分时小 key 靠前）。

---@alias ZsetDir 1|-1
---@alias ZsetAction 1|2|3|4
---@alias ZsetDelReason "evict"|"remove"

---@class ZsetOrderSpec
---@field [integer] ZsetDir 各分值维度的排序方向（从 1 开始连续，最多 8 维）
---@field key_dir? ZsetDir 所有分值维度相等时按 key 决胜的方向，默认 `1`（升序）

---@class ZsetCoreRangeEntry
---@field key integer 元素唯一 64 位整数 ID
---@field score integer 第 1 维 64 位整数分值
---@field scores? integer[] 多维模式（`dims() > 1`）下的完整分值数组；单维模式下为 `nil`
---@field rank integer 1-based 名次

---@class ZsetRangeEntry : ZsetCoreRangeEntry
---@field data any 该元素关联的业务数据

---@alias ZsetOnSet fun(key: integer, data: any, prev_data: any, is_new: boolean)
---@alias ZsetOnDel fun(key: integer, data: any, reason: ZsetDelReason)

---@class ZsetCreateOpts
---@field on_set? ZsetOnSet 新上榜（`is_new = true`）或在榜更新（`is_new = false`）回调
---@field on_del? ZsetOnDel 下榜回调，`reason` 为 `"evict"`（被挤下榜）或 `"remove"`（主动删除）

---@class ZsetCore
local ZsetCore = {}

---插入或更新元素分值（需传入与 `dims()` 一致的整数个数）。
---@param key integer 元素唯一 64 位整数 ID
---@param score integer 第 1 维 64 位整数分值
---@param ... integer 其余维度的 64 位整数分值
---@return ZsetAction action `INSERTED` | `UPDATED` | `UNCHANGED` | `REJECTED`
---@return integer|nil evicted_key 仅当 `action == INSERTED` 且挤掉原末尾元素时返回被挤掉的 key
function ZsetCore:update(key, score, ...) end

---仅当元素不存在、或新分值严格优于已有分值时写入或更新。
---@param key integer
---@param score integer
---@param ... integer
---@return ZsetAction action `INSERTED` | `UPDATED` | `UNCHANGED` | `REJECTED`
---@return integer|nil evicted_key
function ZsetCore:update_if_better(key, score, ...) end

---判断元素是否存在。
---@param key integer
---@return boolean
function ZsetCore:has(key) end

---获取元素各维分值（多返回值 `s1, s2, ...`）；不存在返回 `nil`。
---@param key integer
---@return integer|nil ...
function ZsetCore:getscore(key) end

---获取元素 1-based 名次；不存在返回 `nil`。
---@param key integer
---@return integer|nil
function ZsetCore:rank(key) end

---删除元素；返回元素原是否存在并成功删除。
---@param key integer
---@return boolean
function ZsetCore:delete(key) end

---按 0-based 闭区间 `[start, stop]` 查询范围元素（支持负数索引，语义同 Redis `ZRANGE`）。
---@param start integer
---@param stop integer
---@return ZsetCoreRangeEntry[]
function ZsetCore:range(start, stop) end

---按 0-based 闭区间 `[start, stop]` 仅返回按名次排列的 key 数组（零逐项临时表分配）。
---省略参数时默认返回全榜（`0, -1`）。
---@param start? integer
---@param stop? integer
---@return integer[]
function ZsetCore:range_keys(start, stop) end

---返回当前元素数量（同样支持 `#c`）。
---@return integer
function ZsetCore:len() end

---返回当前集合的分值维度数（1~8）。
---@return integer
function ZsetCore:dims() end

---清空全部元素，保留 `max_length` 与排序配置。
function ZsetCore:clear() end

---@class zset_core
---@field INSERTED 1 新上榜
---@field UPDATED 2 在榜且分值变化
---@field UNCHANGED 3 在榜且分值未变（或 `update_if_better` 未更优）
---@field REJECTED 4 满榜未入榜
local zset_core = {}

---@param max_length? integer 最大元素数量，默认 `0`（不限制）
---@param order? boolean|integer|ZsetOrderSpec
---@return ZsetCore
function zset_core.create(max_length, order) end

---@class Zset
local Zset = {}

---绑定或解绑事件回调（传 `nil` 解绑）。
---@param on_set? ZsetOnSet
---@param on_del? ZsetOnDel
function Zset:set_listener(on_set, on_del) end

---插入或更新元素（托管 `data` 并在状态提交后分发事件，回调内可安全 `yield`）。
---若分值 `UNCHANGED` 但 `data ~= prev_data`，仍会原位更新 `data` 并触发 `on_set(key, data, prev_data, false)`。
---@param key integer
---@param data any 关联的业务数据（无附加数据时传 `nil`）
---@param score integer
---@param ... integer
---@return boolean ok 是否留在榜中（`action ~= REJECTED`）
---@return ZsetAction action
---@return integer|nil evicted_key 被挤下榜的原末尾 key
function Zset:update(key, data, score, ...) end

---仅当元素不存在、或新分值严格优于已有分值时写入并触发事件（保留历史最好成绩）。
---未更优或未入榜时不覆盖旧 `data`、不触发回调。
---@param key integer
---@param data any
---@param score integer
---@param ... integer
---@return boolean changed 是否实际新入榜或刷新了更好分值
---@return ZsetAction action
---@return integer|nil evicted_key
function Zset:update_if_better(key, data, score, ...) end

---无事件恢复写入（用于存盘加载/重放，不触发 `on_set` 与 `on_del`）。
---@param key integer
---@param data any
---@param score integer
---@param ... integer
---@return boolean ok
---@return ZsetAction action
---@return integer|nil evicted_key
function Zset:restore(key, data, score, ...) end

---删除元素；若原在榜则清理 `data` 并触发 `on_del(key, old_data, "remove")`。
---@param key integer
---@return boolean
function Zset:delete(key) end

---判断元素是否在榜（可区分“在榜但 `data == nil`”与“不在榜”）。
---@param key integer
---@return boolean
function Zset:has(key) end

---获取元素各维分值（多返回值 `s1, s2, ...`）；不存在返回 `nil`。
---@param key integer
---@return integer|nil ...
function Zset:getscore(key) end

---获取元素关联的业务数据；不存在返回 `nil`。
---@param key integer
---@return any
function Zset:getdata(key) end

---仅更新已在榜元素的关联业务数据，不改动分值与名次。
---若 `data ~= prev`，先提交状态再触发 `on_set(key, data, prev, false)`（回调内可安全 `yield` 或重入）。
---元素不在榜时返回 `false`，不写入数据也不触发回调。
---@param key integer
---@param data any
---@return boolean ok 元素是否在榜
function Zset:setdata(key, data) end

---获取元素 1-based 名次；不存在返回 `nil`。
---@param key integer
---@return integer|nil
function Zset:rank(key) end

---按 0-based 闭区间 `[start, stop]` 查询范围元素，条目附带 `data` 字段。
---@param start integer
---@param stop integer
---@return ZsetRangeEntry[]
function Zset:range(start, stop) end

---按 0-based 闭区间 `[start, stop]` 仅返回按名次排列的 key 数组（零逐项临时表分配）。
---省略参数时默认返回全榜（`0, -1`）。
---@param start? integer
---@param stop? integer
---@return integer[]
function Zset:range_keys(start, stop) end

---按 0-based 闭区间 `[start, stop]` 返回轻量快照迭代器，按名次依次产出 `key, data`。
---省略参数时默认遍历全榜（`0, -1`）；迭代基于 key 快照，遍历期间可安全 `yield` 或修改集合。
---@param start? integer
---@param stop? integer
---@return fun(): integer|nil, any
function Zset:iter(start, stop) end

---返回当前元素数量（同样支持 `#zs`）。
---@return integer
function Zset:len() end

---返回当前集合的分值维度数（1~8）。
---@return integer
function Zset:dims() end

---清空全部元素与业务数据（不触发 `on_del`）。
function Zset:clear() end

---@class zset
---@field INSERTED 1
---@field UPDATED 2
---@field UNCHANGED 3
---@field REJECTED 4
local zset = {}

---@param max_length? integer 最大元素数量，默认 `0`（不限制）
---@param order? boolean|integer|ZsetOrderSpec
---@param opts? ZsetCreateOpts
---@return Zset
function zset.create(max_length, order, opts) end

return zset
