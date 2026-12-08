`key` 和 `score` 均为 64 位有符号整数（Lua 5.4 原生 `integer`），需要业务侧为每个元素提供唯一整数 ID。

## 排序与同分规则

底层跳表按 `(score 升序, key 升序)` 维护：

- **升序模式（默认，`reverse = false` / `0`）**：`score` 越小名次越靠前；同分时 `key` 越小越靠前；超出 `max_length` 时淘汰末尾（分数最大、同分 `key` 最大）。
- **降序模式（`reverse = true` / 非 0）**：`score` 越大名次越靠前；同分时 `key` 越大越靠前；超出 `max_length` 时淘汰末尾（分数最小、同分 `key` 最小）。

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
local zs = zset.create(1000)      -- 默认升序，最大长度 1000（0 表示不限制）
-- local zs = zset.create(1000, 1)    -- 传非 0 整数或 true 为降序
-- local zs = zset.create(1000, true) -- 同样为降序
```

3. **插入或更新元素分数**

```lua
local zs = zset.create(2)
zs:update(1001, 88) -- 未触发淘汰，返回 nil
zs:update(1002, 77) -- 未触发淘汰，返回 nil
local evicted = zs:update(1003, 99) -- 超出长度时返回被淘汰的 key 列表，如 {1003}
-- 升序淘汰末尾最大分 -> {1003}；降序淘汰末尾最小分 -> {1002}
```

4. **获取元素分数与名次**

```lua
local score = zs:getscore(1001) -- 88，不存在返回 nil
local rank = zs:rank(1001)      -- 1-based 名次，不存在返回 nil
local count = zs:len()          -- 当前元素数量（同样支持 #zs）
```

5. **删除元素与清空**

```lua
local deleted = zs:delete(1002) -- 返回 boolean，表示元素原是否存在并被删除
zs:clear()                      -- 清空集合，保留 max_length 与 reverse 配置
```

6. **范围查询**

```lua
local res = zs:range(0, 9)  -- 0-based 闭区间，获取第 1~10 名
local all = zs:range(0, -1) -- 支持负数索引，-1 表示最后一名
for i, v in ipairs(res) do
    print(v.key, v.score, v.rank) -- rank 为 1-based 名次
end
```
