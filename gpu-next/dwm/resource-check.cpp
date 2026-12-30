// Rebuild all six G188 CreateResource requests and a separate pre-residency
// RenderCb failure. Dimensions, handles and data are synthetic. The callback
// checks model a single WDDM device, not actual hardware or an OS scheduler.
#define ZORN_RESOURCE_CHECK
#include "adapter-check.cpp"
