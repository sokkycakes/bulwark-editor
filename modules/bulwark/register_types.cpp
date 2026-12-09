#include "register_types.h"

#include "bw_native.h"
#include "core/object/class_db.h"

void initialize_bulwark_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	GDREGISTER_CLASS(BulwarkNative);
}

void uninitialize_bulwark_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
}
