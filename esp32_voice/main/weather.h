#ifndef WEATHER_H
#define WEATHER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 后台任务：每 12 分钟从 wttr.in 取一次天气缓存起来，
 * 用户问"今天天气怎么样"时直接读缓存回答，不用现场等 HTTP。 */
void weather_start(void);

/* 取缓存的天气文本，例如"附近有零星降雨，9 度"。
 * 返回 false = 还没取到（首次开机几秒内）。 */
bool weather_get(char *out, int cap);

#ifdef __cplusplus
}
#endif

#endif
