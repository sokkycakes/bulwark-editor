/*
 * gdext_bw_native.c - Godot 4.5 C GDExtension exposing BulwarkNative
 *
 * Bridges GDScript editor UI directly to Bulwark Engine's C core
 * (VFS, FTEMANIFEST, IQM/Studio model decoding, Scene/Prefab resolver,
 * .bmap procedural editing, and bwbake FTEW world compilation).
 */

#include "core/extension/gdextension_interface.h"
#include "bw_vfs_model.h"
#include "../thirdparty/bulwark-engine/src/common/common.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Opaque value sizes on 64-bit Godot 4.5 (with generous alignment & slack). */
typedef struct { uint64_t words[8]; } bw_gd_string_t;
typedef struct { uint64_t words[8]; } bw_gd_stringname_t;
typedef struct { uint64_t words[4]; } bw_gd_variant_t;

static GDExtensionClassLibraryPtr s_library = NULL;
static GDExtensionInterfaceGetProcAddress s_get_proc_address = NULL;

static GDExtensionInterfaceClassdbConstructObject2 fn_classdb_construct_object2 = NULL;
static GDExtensionInterfaceClassdbRegisterExtensionClass4 fn_register_class4 = NULL;
static GDExtensionInterfaceClassdbRegisterExtensionClassMethod fn_register_method = NULL;
static GDExtensionInterfaceObjectSetInstance fn_object_set_instance = NULL;
static GDExtensionInterfaceObjectSetInstanceBinding fn_object_set_instance_binding = NULL;
static GDExtensionInterfaceStringNewWithUtf8Chars fn_string_new_utf8 = NULL;
static GDExtensionInterfaceStringToUtf8Chars fn_string_to_utf8 = NULL;
static GDExtensionInterfaceStringNameNewWithUtf8Chars fn_string_name_new_utf8 = NULL;
static GDExtensionInterfaceGetVariantFromTypeConstructor fn_get_variant_from_type = NULL;
static GDExtensionInterfaceGetVariantToTypeConstructor fn_get_variant_to_type = NULL;
static GDExtensionInterfaceVariantGetPtrDestructor fn_variant_get_ptr_destructor = NULL;
static GDExtensionInterfaceVariantGetType fn_variant_get_type = NULL;
static GDExtensionInterfaceVariantDestroy fn_variant_destroy = NULL;
static GDExtensionInterfaceVariantStringify fn_variant_stringify = NULL;

static GDExtensionPtrDestructor fn_string_dtor = NULL;
static GDExtensionPtrDestructor fn_string_name_dtor = NULL;
static GDExtensionVariantFromTypeConstructorFunc fn_var_from_string = NULL;
static GDExtensionTypeFromVariantConstructorFunc fn_string_from_var = NULL;

static const GDExtensionInstanceBindingCallbacks s_binding_callbacks = {
	NULL, /* create_callback */
	NULL, /* free_callback */
	NULL  /* reference_callback */
};

typedef struct {
	int dummy;
} bw_native_instance_t;

static void bw_init_string_name(bw_gd_stringname_t *sn, const char *cstr)
{
	memset(sn, 0, sizeof(*sn));
	if (fn_string_name_new_utf8) {
		fn_string_name_new_utf8(sn, cstr ? cstr : "");
	}
}

static void bw_free_string_name(bw_gd_stringname_t *sn)
{
	if (fn_string_name_dtor) {
		fn_string_name_dtor(sn);
	}
}

static char *bw_dup_cstr(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	char *out = (char *)malloc(n + 1);
	if (!out) {
		return NULL;
	}
	if (n > 0) {
		memcpy(out, s, n);
	}
	out[n] = '\0';
	return out;
}

static char *bw_string_ptr_to_cstr(GDExtensionConstStringPtr gd_str)
{
	GDExtensionInt len = fn_string_to_utf8 ? fn_string_to_utf8(gd_str, NULL, 0) : 0;
	if (len < 0) {
		len = 0;
	}
	char *out = (char *)malloc((size_t)len + 1);
	if (!out) {
		return NULL;
	}
	if (len > 0 && fn_string_to_utf8) {
		fn_string_to_utf8(gd_str, out, len);
	}
	out[len] = '\0';
	return out;
}

static char *bw_variant_to_cstr(GDExtensionConstVariantPtr v)
{
	if (!v || !fn_variant_get_type) {
		return bw_dup_cstr("");
	}
	GDExtensionVariantType vtype = fn_variant_get_type(v);
	if (vtype == GDEXTENSION_VARIANT_TYPE_NIL) {
		return bw_dup_cstr("");
	}
	bw_gd_string_t str_buf;
	memset(&str_buf, 0, sizeof(str_buf));
	if (vtype == GDEXTENSION_VARIANT_TYPE_STRING && fn_string_from_var) {
		fn_string_from_var(&str_buf, (GDExtensionVariantPtr)v);
	} else if (fn_variant_stringify) {
		fn_variant_stringify(v, &str_buf);
	} else {
		return bw_dup_cstr("");
	}
	char *out = bw_string_ptr_to_cstr(&str_buf);
	if (fn_string_dtor) {
		fn_string_dtor(&str_buf);
	}
	return out ? out : bw_dup_cstr("");
}

static void bw_cstr_to_variant(const char *s, GDExtensionVariantPtr r_ret)
{
	if (!r_ret || !fn_string_new_utf8 || !fn_var_from_string) {
		return;
	}
	bw_gd_string_t str_buf;
	memset(&str_buf, 0, sizeof(str_buf));
	fn_string_new_utf8(&str_buf, s ? s : "");
	fn_var_from_string(r_ret, &str_buf);
	if (fn_string_dtor) {
		fn_string_dtor(&str_buf);
	}
}

static GDExtensionObjectPtr bw_create_instance(void *p_class_userdata, GDExtensionBool p_notify_postinitialize)
{
	(void)p_class_userdata;
	(void)p_notify_postinitialize;

	bw_gd_stringname_t parent_name;
	bw_gd_stringname_t class_name;
	bw_init_string_name(&parent_name, "RefCounted");
	bw_init_string_name(&class_name, "BulwarkNative");

	GDExtensionObjectPtr obj = fn_classdb_construct_object2(&parent_name);
	bw_native_instance_t *inst = (bw_native_instance_t *)calloc(1, sizeof(bw_native_instance_t));

	if (obj && inst) {
		fn_object_set_instance(obj, &class_name, inst);
		if (fn_object_set_instance_binding) {
			fn_object_set_instance_binding(obj, s_library, inst, &s_binding_callbacks);
		}
	} else {
		free(inst);
	}

	bw_free_string_name(&class_name);
	bw_free_string_name(&parent_name);
	return obj;
}

static void bw_free_instance(void *p_class_userdata, GDExtensionClassInstancePtr p_instance)
{
	(void)p_class_userdata;
	free(p_instance);
}

static void bw_call_native_method(void *p_method_userdata,
				  GDExtensionClassInstancePtr p_instance,
				  const GDExtensionConstVariantPtr *p_args,
				  GDExtensionInt p_argument_count,
				  GDExtensionVariantPtr r_return,
				  GDExtensionCallError *r_error)
{
	(void)p_method_userdata;
	(void)p_instance;

	char *cmd = (p_argument_count > 0 && p_args) ? bw_variant_to_cstr(p_args[0]) : bw_dup_cstr("");
	char *arg1 = (p_argument_count > 1 && p_args) ? bw_variant_to_cstr(p_args[1]) : bw_dup_cstr("");
	char *arg2 = (p_argument_count > 2 && p_args) ? bw_variant_to_cstr(p_args[2]) : bw_dup_cstr("");
	char *arg3 = (p_argument_count > 3 && p_args) ? bw_variant_to_cstr(p_args[3]) : bw_dup_cstr("");

	char *res = BWM_DispatchNativeCall(cmd ? cmd : "",
					   arg1 ? arg1 : "",
					   arg2 ? arg2 : "",
					   arg3 ? arg3 : "");

	bw_cstr_to_variant(res ? res : "", r_return);

	if (res) {
		Mem_Free(res);
	}
	free(cmd);
	free(arg1);
	free(arg2);
	free(arg3);

	if (r_error) {
		r_error->error = GDEXTENSION_CALL_OK;
		r_error->argument = 0;
		r_error->expected = 0;
	}
}

static void bw_register_classes(void)
{
	bw_gd_stringname_t class_name;
	bw_gd_stringname_t parent_name;
	bw_init_string_name(&class_name, "BulwarkNative");
	bw_init_string_name(&parent_name, "RefCounted");

	GDExtensionClassCreationInfo4 info;
	memset(&info, 0, sizeof(info));
	info.is_virtual = 0;
	info.is_abstract = 0;
	info.is_exposed = 1;
	info.is_runtime = 0;
	info.create_instance_func = bw_create_instance;
	info.free_instance_func = bw_free_instance;

	fn_register_class4(s_library, &class_name, &parent_name, &info);

	/* Register call_native(cmd: String, arg1: String = "", arg2: String = "", arg3: String = "") -> String */
	bw_gd_stringname_t method_name;
	bw_gd_stringname_t hint_empty;
	bw_gd_stringname_t arg_names[4];
	bw_gd_stringname_t ret_name;

	bw_init_string_name(&method_name, "call_native");
	bw_init_string_name(&hint_empty, "");
	bw_init_string_name(&arg_names[0], "cmd");
	bw_init_string_name(&arg_names[1], "arg1");
	bw_init_string_name(&arg_names[2], "arg2");
	bw_init_string_name(&arg_names[3], "arg3");
	bw_init_string_name(&ret_name, "result");

	GDExtensionPropertyInfo ret_info;
	memset(&ret_info, 0, sizeof(ret_info));
	ret_info.type = GDEXTENSION_VARIANT_TYPE_STRING;
	ret_info.name = &ret_name;
	ret_info.class_name = &hint_empty;
	ret_info.hint = 0;
	ret_info.hint_string = &hint_empty;
	ret_info.usage = 6; /* PROPERTY_USAGE_DEFAULT */

	GDExtensionPropertyInfo args_info[4];
	GDExtensionClassMethodArgumentMetadata args_meta[4];
	for (int i = 0; i < 4; i++) {
		memset(&args_info[i], 0, sizeof(args_info[i]));
		args_info[i].type = GDEXTENSION_VARIANT_TYPE_STRING;
		args_info[i].name = &arg_names[i];
		args_info[i].class_name = &hint_empty;
		args_info[i].hint = 0;
		args_info[i].hint_string = &hint_empty;
		args_info[i].usage = 6;
		args_meta[i] = GDEXTENSION_METHOD_ARGUMENT_METADATA_NONE;
	}

	bw_gd_variant_t def_vars[3];
	GDExtensionVariantPtr def_ptrs[3];
	for (int i = 0; i < 3; i++) {
		memset(&def_vars[i], 0, sizeof(def_vars[i]));
		bw_cstr_to_variant("", &def_vars[i]);
		def_ptrs[i] = &def_vars[i];
	}

	GDExtensionClassMethodInfo minfo;
	memset(&minfo, 0, sizeof(minfo));
	minfo.name = &method_name;
	minfo.method_userdata = NULL;
	minfo.call_func = bw_call_native_method;
	minfo.ptrcall_func = NULL;
	minfo.method_flags = GDEXTENSION_METHOD_FLAGS_DEFAULT;
	minfo.has_return_value = 1;
	minfo.return_value_info = &ret_info;
	minfo.return_value_metadata = GDEXTENSION_METHOD_ARGUMENT_METADATA_NONE;
	minfo.argument_count = 4;
	minfo.arguments_info = args_info;
	minfo.arguments_metadata = args_meta;
	minfo.default_argument_count = 3;
	minfo.default_arguments = def_ptrs;

	fn_register_method(s_library, &class_name, &minfo);

	for (int i = 0; i < 3; i++) {
		if (fn_variant_destroy) {
			fn_variant_destroy(&def_vars[i]);
		}
	}
	bw_free_string_name(&ret_name);
	for (int i = 0; i < 4; i++) {
		bw_free_string_name(&arg_names[i]);
	}
	bw_free_string_name(&hint_empty);
	bw_free_string_name(&method_name);
	bw_free_string_name(&parent_name);
	bw_free_string_name(&class_name);
}

static void bw_initialize_level(void *userdata, GDExtensionInitializationLevel p_level)
{
	(void)userdata;
	if (p_level == GDEXTENSION_INITIALIZATION_SCENE) {
		bw_register_classes();
	}
}

static void bw_deinitialize_level(void *userdata, GDExtensionInitializationLevel p_level)
{
	(void)userdata;
	(void)p_level;
}

GDExtensionBool bulwark_gdextension_init(GDExtensionInterfaceGetProcAddress p_get_proc_address,
					 GDExtensionClassLibraryPtr p_library,
					 GDExtensionInitialization *r_initialization)
{
	s_get_proc_address = p_get_proc_address;
	s_library = p_library;

	fn_classdb_construct_object2 = (GDExtensionInterfaceClassdbConstructObject2)p_get_proc_address("classdb_construct_object2");
	fn_register_class4 = (GDExtensionInterfaceClassdbRegisterExtensionClass4)p_get_proc_address("classdb_register_extension_class4");
	fn_register_method = (GDExtensionInterfaceClassdbRegisterExtensionClassMethod)p_get_proc_address("classdb_register_extension_class_method");
	fn_object_set_instance = (GDExtensionInterfaceObjectSetInstance)p_get_proc_address("object_set_instance");
	fn_object_set_instance_binding = (GDExtensionInterfaceObjectSetInstanceBinding)p_get_proc_address("object_set_instance_binding");
	fn_string_new_utf8 = (GDExtensionInterfaceStringNewWithUtf8Chars)p_get_proc_address("string_new_with_utf8_chars");
	fn_string_to_utf8 = (GDExtensionInterfaceStringToUtf8Chars)p_get_proc_address("string_to_utf8_chars");
	fn_string_name_new_utf8 = (GDExtensionInterfaceStringNameNewWithUtf8Chars)p_get_proc_address("string_name_new_with_utf8_chars");
	fn_get_variant_from_type = (GDExtensionInterfaceGetVariantFromTypeConstructor)p_get_proc_address("get_variant_from_type_constructor");
	fn_get_variant_to_type = (GDExtensionInterfaceGetVariantToTypeConstructor)p_get_proc_address("get_variant_to_type_constructor");
	fn_variant_get_ptr_destructor = (GDExtensionInterfaceVariantGetPtrDestructor)p_get_proc_address("variant_get_ptr_destructor");
	fn_variant_get_type = (GDExtensionInterfaceVariantGetType)p_get_proc_address("variant_get_type");
	fn_variant_destroy = (GDExtensionInterfaceVariantDestroy)p_get_proc_address("variant_destroy");
	fn_variant_stringify = (GDExtensionInterfaceVariantStringify)p_get_proc_address("variant_stringify");

	if (!fn_classdb_construct_object2 || !fn_register_class4 || !fn_register_method ||
	    !fn_object_set_instance || !fn_string_new_utf8 || !fn_string_to_utf8 ||
	    !fn_string_name_new_utf8 || !fn_get_variant_from_type || !fn_get_variant_to_type ||
	    !fn_variant_get_ptr_destructor || !fn_variant_get_type || !fn_variant_destroy) {
		return 0;
	}

	fn_string_dtor = fn_variant_get_ptr_destructor(GDEXTENSION_VARIANT_TYPE_STRING);
	fn_string_name_dtor = fn_variant_get_ptr_destructor(GDEXTENSION_VARIANT_TYPE_STRING_NAME);
	fn_var_from_string = fn_get_variant_from_type(GDEXTENSION_VARIANT_TYPE_STRING);
	fn_string_from_var = fn_get_variant_to_type(GDEXTENSION_VARIANT_TYPE_STRING);

	r_initialization->initialize = bw_initialize_level;
	r_initialization->deinitialize = bw_deinitialize_level;
	r_initialization->userdata = NULL;
	r_initialization->minimum_initialization_level = GDEXTENSION_INITIALIZATION_SCENE;

	return 1;
}
