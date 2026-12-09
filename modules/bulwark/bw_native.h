#ifndef BW_NATIVE_H
#define BW_NATIVE_H

#include "core/object/ref_counted.h"

class BulwarkNative : public RefCounted {
	GDCLASS(BulwarkNative, RefCounted);

protected:
	static void _bind_methods();

public:
	String call_native(const String &p_cmd,
			   const String &p_arg1 = String(),
			   const String &p_arg2 = String(),
			   const String &p_arg3 = String());
};

#endif // BW_NATIVE_H
