#pragma once

#include "alang/value.h"

namespace alang {

// Own-field snapshots. Iterators return (key) or (key, value), and zero values
// at the end. Order is unspecified; later writes/deletes do not affect a snapshot.
// Like other VM factories, returned Values must be rooted before further allocation.
Value field_keys(VM& vm, const Value& object);
Value field_items(VM& vm, const Value& object);

// Installs the static object.* functions on vm.object_class during type setup.
void register_object(VM& vm);

} // namespace alang
