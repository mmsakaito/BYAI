#include "esp_log.h"
#include "sysdef.h"
#include "app_test.h"
#include <string.h>
#include "esp_heap_caps.h"

#include "kernel.h"
#include "st7789.h"

void main_test(void *p) {
	while (1){
		static int i=0;
		i=i+1;
	}

}
