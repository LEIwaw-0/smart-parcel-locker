#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void wifi_connect(void);
bool wifi_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif
