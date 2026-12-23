import_test_state.calls = import_test_state.calls + 1
if (import_test_state.calls == 1) {
    return 1 / 0
}
return { .calls: import_test_state.calls }
