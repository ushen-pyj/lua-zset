`key` 和各维 `score` 均为 64 位有符号整数（Lua 5.4 原生 `integer`），需要业务侧为每个元素提供唯一整数 ID。支持 **1~8 维复合排序键**，所有比较均在纯 C 层完成，无 Lua 回调开销。

## 排序与同分规则

底层跳表直接按配置好的逻辑名次从头到尾维护（第 1 名在头部，超长淘汰始终从尾部进行）：

- **单维升序（默认，`order = nil` / `false` / `0`）**：`score` 越小越靠前，同分 `key` 越小越靠前。
- **单维降序（`order = true` / 非 `0` 整数）**：`score` 越大越靠前，同分 `key` 越大越靠前（兼容旧 `reverse` 行为）。
- **多维排序规格表（`order = { dir1, dir2, ..., key_dir = dir }`）**：
  - 数组部分按顺序声明 1~8 维 `score` 的排序方向，每一维使用 `1`（升序）或 `-1`（降序）。
  - 可选字段 `key_dir` 指定所有分值维度相等时按 `key` 决胜的方向，默认 `1`（升序，即小 `key` 靠前）。
  - 示例：`{ -1 }`（等价于 `{ -1, key_dir = 1 }`）表示单维降序且同分小 `key` 靠前；`{ -1, -1, 1 }` 表示主分降序、次分降序、时间升序、同分小 `key` 靠前。

## 编译

`LUA_INC` 需指向宿主（如 skynet）的 Lua 5.4 头文件目录：

```bash
make LUA_INC=/path/to/skynet/3rd/lua
```

## 使用示例

1. **加载模块**

```lua
local zset = require "zset"
```

2. **创建有序集合**

```lua
local zs = zset.create(1000)                      -- 默认单维升序，最大长度 1000（0 表示不限制）
-- local zs = zset.create(1000, true)             -- 单维降序（同分大 key 靠前）
-- local zs = zset.create(1000, { -1 })              -- 单维降序，同分小 key 靠前
-- local zs = zset.create(1000, { -1, -1, 1 })       -- 3 维：主分降序、次分降序、时间升序，同分小 key 靠前
-- local zs = zset.create(1000, { -1, 1, key_dir = -1 }) -- 显式指定同分大 key 靠前
```

3. **插入或更新元素分数**

```lua
local zs = zset.create(2)
zs:update(1001, 88) -- 未触发淘汰，返回 nil
zs:update(1002, 77) -- 未触发淘汰，返回 nil
local evicted = zs:update(1003, 99) -- 超出长度时返回被淘汰的 key 列表，如 {1003}

-- 多维排行榜（例如：主分降序、战力降序、达标时间升序）
local rank = zset.create(100, { -1, -1, 1 })
rank:update(1001, 5000, 120000, 1700000100)

-- 仅当更优时更新（保留历史最好成绩）
local updated, ev = rank:update_if_better(1001, 4800, 130000, 1700000200) -- false, nil
local updated2, ev2 = rank:update_if_better(1001, 5000, 130000, 1700000300) -- true, nil
```

4. **获取元素分数、维度与名次**

```lua
local score = zs:getscore(1001)       -- 单维返回 1 个整数，不存在返回 nil
local s1, s2, s3 = rank:getscore(1001) -- 多维按维度多返回值返回，零 table 分配
local r = zs:rank(1001)               -- 1-based 名次，不存在返回 nil
local count = zs:len()                -- 当前元素数量（同样支持 #zs）
local dims = rank:dims()              -- 维度数，此处为 3
```

5. **删除元素与清空**

```lua
local deleted = zs:delete(1002) -- 返回 boolean，表示元素原是否存在并被删除
zs:clear()                      -- 清空集合，保留 max_length 与排序配置
```

6. **范围查询**

```lua
local res = zs:range(0, 9)  -- 0-based 闭区间，获取第 1~10 名
local all = zs:range(0, -1) -- 支持负数索引，-1 表示最后一名
for i, v in ipairs(res) do
    -- 单维：v = { key = ..., score = s1, rank = 1..N }
    -- 多维：v = { key = ..., score = s1, scores = { s1, s2, ... }, rank = 1..N }
    print(v.key, v.score, v.rank)
end
```
