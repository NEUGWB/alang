-- Lua 5.5 reference workloads for benchmark_workloads.cpp.
-- Each function starts from fresh local state. Compilation and output are not timed.

local function integer_loop()
    local sum = 0
    local i = 0
    while i < 2000000 do
        if i % 2 == 0 then
            sum = sum + i
        else
            sum = sum - i
        end
        i = i + 1
    end
    return sum
end

local function function_calls()
    local function add3(a, b, c)
        return a + b + c
    end

    local sum = 0
    local i = 0
    while i < 1000000 do
        sum = sum + add3(i, 1, 2)
        i = i + 1
    end
    return sum
end

local function closure_upvalue()
    local function make_counter()
        local value = 0
        return function()
            value = value + 1
            return value
        end
    end

    local next_value = make_counter()
    local sum = 0
    local i = 0
    while i < 1000000 do
        sum = sum + next_value()
        i = i + 1
    end
    return sum
end

local function object_method()
    local Counter = {}
    Counter.__index = Counter
    function Counter:step(delta)
        self.value = self.value + delta
        return self.value
    end

    local counter = setmetatable({value = 0}, Counter)
    local sum = 0
    local i = 0
    while i < 500000 do
        sum = sum + counter:step(1)
        i = i + 1
    end
    return sum
end

local function array_push_get()
    local values = {}
    local i = 0
    while i < 500000 do
        table.insert(values, i)
        i = i + 1
    end

    local sum = 0
    i = 0
    while i < 500000 do
        sum = sum + values[i + 1]
        i = i + 1
    end
    return sum
end

local workloads = {
    {"integer-loop", integer_loop, -1000000},
    {"function-calls", function_calls, 500002500000},
    {"closure-upvalue", closure_upvalue, 500000500000},
    {"object-method", object_method, 125000250000},
    {"array-push-get", array_push_get, 124999750000},
}

for _, workload in ipairs(workloads) do
    local name, run, expected = workload[1], workload[2], workload[3]
    local samples = {}
    for trial = 0, 5 do
        local start = os.clock()
        local result = run()
        local elapsed = (os.clock() - start) * 1000
        assert(result == expected, name .. ": unexpected result")
        if trial ~= 0 then
            samples[#samples + 1] = elapsed
        end
    end
    table.sort(samples)
    io.write(string.format("%-18s result=%d  median=%.3f ms  min=%.3f ms  max=%.3f ms\n",
        name, expected, samples[3], samples[1], samples[5]))
end
