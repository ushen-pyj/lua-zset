基于跳表实现的 64 位整数有序集合，采用 **`zset.core`（C 算法核心）+ `zset.lua`（Lua 业务封装）** 两层结构：

- **`zset.core`**（`zset/core.so`）：纯 C 跳表实现，支持 **1~8 维复合 64 位整数排序键**，不持有业务对象、不在 C 内调回 Lua；单次更新零临时表分配，返回精确的 `(action, evicted_key)`。
- **`zset`**（`zset.lua`）：在 Lua 层托管每个 `key` 对应的业务 `data` 并分发正交事件回调（`on_set` / `on_del`），回调在状态提交且退出 C 栈后触发，**可安全 `yield`（如 skynet RPC）或重入**；同时提供无事件 `restore` 用于存盘加载。

## 排序与同分规则

底层跳表直接按配置好的逻辑名次从头到尾维护（第 1 名在头部，超长淘汰始终从尾部进行）：

- **单维升序（默认，`order = nil` / `false` / `0`）**：`score` 越小越靠前，同分 `key` 越小越靠前。
- **单维降序（`order = true` / 非 `0` 整数）**：`score` 越大越靠前，同分 `key` 越大越靠前（兼容旧 `reverse` 行为）。
- **多维排序规格表（`order = { dir1, dir2, ..., key_dir = dir }`）**：
  - 数组部分按顺序声明 1~8 维 `score` 的排序方向，每一维仅接受 `1`（升序）或 `-1`（降序）。
  - 可选字段 `key_dir` 指定所有分值维度相等时按 `key` 决胜的方向，默认 `1`（升序，即小 `key` 靠前）。
  - 示例：`{ -1 }`（等价于 `{ -1, key_dir = 1 }`）表示单维降序且同分小 `key` 靠前；`{ -1, -1, 1 }` 表示主分降序、次分降序、时间升序、同分小 `key` 靠前。

## 状态常量（`action`）

`update` 与 `update_if_better` 返回的状态码：

- `INSERTED (1)`：原不在榜，本次新上榜（若挤掉原末尾，第二个返回值为被挤掉的 `evicted_key`，否则为 `nil`）
- `UPDATED (2)`：原已在榜，本次分值变化并仍在榜（`evicted_key` 为 `nil`）
- `UNCHANGED (3)`：原已在榜，分值未变，或 `update_if_better` 未更优（`evicted_key` 为 `nil`）
- `REJECTED (4)`：原不在榜，因满榜排不进末尾而未入榜（`evicted_key` 为 `nil`）

## 编译

`LUA_INC` 需指向宿主（如 skynet）的 Lua 5.4 头文件目录：

```bash
make LUA_INC=/path/to/skynet/3rd/lua
```

编译产物为 `zset/core.so`，部署时将 `zset/core.so` 放入 `luaclib/`，将 `zset.lua` 放入 `lualib/`。

## 使用示例

### 1. 业务封装层 `require "zset"`（托管 `data` + 回调）

```lua
local zset = require "zset"

-- 3 维排行榜：主分降序、战力降序、达标时间升序，同分默认小 key 靠前
local rank = zset.create(100, { -1, -1, 1 }, {
    on_set = function(key, data, prev_data, is_new)
        -- is_new == true: 新上榜；false: 在榜更新（不再误触发 on_del）
    end,
    on_del = function(key, data, reason)
        -- key / data 永远是被下榜的记录自身；reason 为 "evict"（被挤掉）或 "remove"（主动删）
    end,
})

-- 存盘恢复（不触发 on_set / on_del）
rank:restore(1001, { name = "A" }, 5000, 120000, 1700000100)

-- 正常写入 / 仅保留历史最好成绩
local ok, action, evicted = rank:update(1002, { name = "B" }, 5200, 110000, 1700000200)
local changed = rank:update_if_better(1001, { name = "A" }, 4800, 130000, 1700000300) -- false

-- 查询、仅改 data 与轻量遍历
local exists = rank:has(1002)
local s1, s2, s3 = rank:getscore(1002)
local data = rank:getdata(1002)
rank:setdata(1002, { name = "B2" }) -- 仅更新 data 并触发 on_set，不改分值与名次
local r = rank:rank(1002)
local top10 = rank:range(0, 9)      -- 每项含 { key, score, scores, rank, data }
local keys = rank:range_keys(0, 9)  -- 仅返回 key 数组（无逐项临时表）
for key, item_data in rank:iter() do
    -- 基于 key 快照的轻量遍历，循环内可安全 yield 或修改榜单
end

-- 主动删除与清空
rank:delete(1001) -- 触发 on_del(1001, data, "remove")
rank:clear()      -- 立刻清空全部节点与业务数据（不触发 on_del）
```

### 2. 纯算法底层 `require "zset.core"`（无 `data` 与回调场景）

```lua
local core = require "zset.core"

local c = core.create(2, { -1 })
local act, ev = c:update(1001, 88) -- core.INSERTED, nil
act, ev = c:update(1002, 77)       -- core.INSERTED, nil
act, ev = c:update(1003, 50)       -- core.REJECTED, nil（满榜未入榜）
act, ev = c:update(1004, 99)       -- core.INSERTED, 1002（上榜并挤掉 1002）
```
