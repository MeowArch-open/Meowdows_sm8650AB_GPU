// Run the extended DDI with a real linked UMD and a synthetic runtime.
#include "../allocation.h"
extern "C" __declspec(dllexport) unsigned char fixture[8192];
alignas(8) unsigned char fixture[8192]{};
#define ZORN_MPO_CHECK
#include "adapter-check.cpp"
