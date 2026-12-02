#include "st67w611_soft_reset.h"

st67w611_status_t meshwf_st67_soft_reset(void)
{
    return st67w611_soft_reset();
}

#if MESHWF_ST67_HW_RESET
st67w611_status_t meshwf_st67_hard_reset(void)
{
    return st67w611_reset();
}
#endif