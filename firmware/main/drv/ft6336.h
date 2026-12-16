#ifndef __FT6336_H__
#define __FT6336_H__

#include <stdint.h>


#define FT6336U_ADDR 0x38
#define FT6336U_ID_REG 0xa8

#define FT6336U_TOUCH_NUM_REG 0x02
#define FT6336U_TOUCH_XH_REG 0x03
#define FT6336U_TOUCH_XL_REG 0x04
#define FT6336U_TOUCH_YH_REG 0x05
#define FT6336U_TOUCH_YL_REG 0x06

#define FT6336U_TOUCH_MAX_NUM   2


typedef struct{
    uint16_t x[FT6336U_TOUCH_MAX_NUM];
    uint16_t y[FT6336U_TOUCH_MAX_NUM];
    uint8_t event[FT6336U_TOUCH_MAX_NUM];
    uint32_t sequence[FT6336U_TOUCH_MAX_NUM];
}touch_data_t;
/*event: 11=notouch 00=down 01=liftup 10=sliding*/
void ft6336u_init(void);
/**
 * @brief Copy the latest complete touch report under the driver's lock.
 * @return Caller-owned snapshot with released slots before the first report.
 * Each slot's sequence changes when a new contact is assigned, including ID reuse.
 * Safe to call from tasks while app_readtouch publishes new reports.
 */
touch_data_t ft6336u_read(void);
void app_readtouch(void *p);

#endif  // __FT6336U_H__
