
function outer_get_nontable(x) local v = inner_get_nontable(x) return v + 1 end
function outer_set_nontable(x) local v = inner_set_nontable(x) return v + 1 end
function outer_get_nilkey() local v = inner_get_nilkey() return v + 1 end
function outer_set_nilkey() local v = inner_set_nilkey() return v + 1 end
function outer_get_nankey() local v = inner_get_nankey() return v + 1 end
function outer_set_nankey() local v = inner_set_nankey() return v + 1 end
function outer_const_arr_overwrite() local v = inner_const_arr_overwrite() return v + 1 end
function outer_const_arr_append() local v = inner_const_arr_append() return v + 1 end
function outer_const_rec_update() local v = inner_const_rec_update() return v + 1 end
function outer_const_rec_insert() local v = inner_const_rec_insert() return v + 1 end
