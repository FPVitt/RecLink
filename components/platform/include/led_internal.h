// led_internal.h -- private hooks between platform.c and led.c/button.c.
#pragma once
void led_hw_init(void);
void batbar_hw_init(void);
void vbat_hw_init(void);
void button_hw_init(void);
