@public
@intrinsic
func volatile_load$[T](ptr: &readonly T): T
    require (@is_scalar(T));

@public
@intrinsic
func volatile_store$[T](ptr: &writeonly T, value: T)
    require (@is_scalar(T));
