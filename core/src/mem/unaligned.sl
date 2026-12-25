@public
@intrinsic
func unaligned_load$[T](ptr: &readonly u8): T;

@public
@intrinsic
func unaligned_store$[T](ptr: &writeonly u8, value: T);
