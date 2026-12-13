static mp_obj_t python_new_submodule(mp_obj_t parent, const char *name)
{
    /* MicroPython caches modules globally by name. Include the complete parent
     * path so leaves such as the BLE and USB keyboard modules stay distinct. */
    const char *parent_name = mp_obj_str_get_str(mp_load_attr(parent, MP_QSTR___name__));
    vstr_t full_name;
    vstr_init(&full_name, strlen(parent_name) + strlen(name) + 2U);
    vstr_add_str(&full_name, parent_name);
    vstr_add_byte(&full_name, '.');
    vstr_add_str(&full_name, name);
    const qstr module_name = qstr_from_strn(full_name.buf, full_name.len);
    vstr_clear(&full_name);

    mp_obj_t module = mp_obj_new_module(module_name);
    python_module_store(parent, name, module);
    return module;
}
