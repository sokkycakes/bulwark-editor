#include "bw_native.h"

extern "C" {
#include "bw_vfs_model.h"
#include "common/common.h"
}

void BulwarkNative::_bind_methods() {
	ClassDB::bind_method(D_METHOD("call_native", "cmd", "arg1", "arg2", "arg3"),
			     &BulwarkNative::call_native,
			     DEFVAL(String()),
			     DEFVAL(String()),
			     DEFVAL(String()));
}

String BulwarkNative::call_native(const String &p_cmd,
				  const String &p_arg1,
				  const String &p_arg2,
				  const String &p_arg3) {
	CharString c_cmd = p_cmd.utf8();
	CharString c_a1 = p_arg1.utf8();
	CharString c_a2 = p_arg2.utf8();
	CharString c_a3 = p_arg3.utf8();

	char *res = BWM_DispatchNativeCall(c_cmd.get_data() ? c_cmd.get_data() : "",
					   c_a1.get_data() ? c_a1.get_data() : "",
					   c_a2.get_data() ? c_a2.get_data() : "",
					   c_a3.get_data() ? c_a3.get_data() : "");
	if (!res) {
		return String();
	}
	String out = String::utf8(res);
	Mem_Free(res);
	return out;
}
