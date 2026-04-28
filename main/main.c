#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_lcd_st7735.h"

#include "GL/gl.h"
#include "zbuffer.h"

// Статистика
#include "esp_heap_caps.h"

static const char *TAG = "LCD_TEST";

// Распиновка
#define LCD_GPIO_SCLK       18
#define LCD_GPIO_MOSI       23
#define LCD_GPIO_RST        4
#define LCD_GPIO_DC         2
#define LCD_GPIO_CS         5
#define LCD_GPIO_BL         21 

// Параметры
#define LCD_H_RES 160
#define LCD_V_RES 128
#define LCD_PIXEL_CLK_HZ       (20 * 1000 * 1000)
#define LCD_SPI_NUM            SPI2_HOST
#define LCD_CMD_BITS           8
#define LCD_PARAM_BITS         8
#define LCD_BITS_PER_PIXEL     16
#define LCD_BL_ON_LEVEL        1

esp_lcd_panel_io_handle_t lcd_io = NULL;
esp_lcd_panel_handle_t lcd_panel = NULL;

// --- ФУНКЦИИ ИНИЦИАЛИЗАЦИИ ИЗ ПРИМЕРА ---

static esp_err_t lcd_backlight_init(void) {
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << LCD_GPIO_BL
    };
    return gpio_config(&bk_gpio_config);
}

static esp_err_t lcd_spi_bus_init(void) {
    spi_bus_config_t buscfg = {
        .sclk_io_num = LCD_GPIO_SCLK,
        .mosi_io_num = LCD_GPIO_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * LCD_V_RES * sizeof(uint16_t)
    };
    return spi_bus_initialize(LCD_SPI_NUM, &buscfg, SPI_DMA_CH_AUTO);
}

// Коллбек для избегания race cond при отрисовке
static volatile bool spi_trans_done = true;

static bool notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx) {
    spi_trans_done = true;
    return false;
}

esp_err_t lcd_init(void) {
    ESP_RETURN_ON_ERROR(lcd_backlight_init(), TAG, "Backlight init failed");
    ESP_RETURN_ON_ERROR(lcd_spi_bus_init(), TAG, "SPI bus init failed");

    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_GPIO_DC,
        .cs_gpio_num = LCD_GPIO_CS,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
        .spi_mode = 0,
        .trans_queue_depth = 10
    };

    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_NUM, &io_config, &lcd_io), 
                        TAG, "IO init failed");

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_GPIO_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, 
        .bits_per_pixel = LCD_BITS_PER_PIXEL,
    };
    
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7735(lcd_io, &panel_config, &lcd_panel), 
                        TAG, "Panel init failed");

    esp_lcd_panel_reset(lcd_panel);
    esp_lcd_panel_init(lcd_panel);
	// Поворот на 90 градусов
	esp_lcd_panel_mirror(lcd_panel, false, true); // По необходимости
	esp_lcd_panel_swap_xy(lcd_panel, true);        // Включаем Swap XY (поворот на 90)
	esp_lcd_panel_set_gap(lcd_panel, 0, 0);        // Если картинка сместится, подправь тут
	
	esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = notify_lvgl_flush_ready };
	esp_lcd_panel_io_register_event_callbacks(lcd_io, &cbs, NULL);
    
    
    esp_lcd_panel_disp_on_off(lcd_panel, true);
	
    // Включаем подсветку
    gpio_set_level(LCD_GPIO_BL, LCD_BL_ON_LEVEL);

    return ESP_OK;
}

// Логгирование
void log_memory_usage() {
    // Общий объем свободной памяти (всех типов)
    size_t total_free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    
    // Самый большой непрерывный блок (важно для выделения буферов)
    size_t largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    
    // Память, доступная конкретно внутри чипа (Internal RAM)
    size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    printf("--- MEMORY STATS ---\n");
    printf("Total Free RAM:    %d bytes (%.2f KB)\n", total_free, total_free / 1024.0);
    printf("Largest Block:     %d bytes (%.2f KB)\n", largest_block, largest_block / 1024.0);
    printf("Internal Free:     %d bytes (%.2f KB)\n", internal_free, internal_free / 1024.0);
    printf("--------------------\n");
}

void draw_cube_scene() {
    static int initialized = 0;
    static ZBuffer *framebuffer = NULL;
    static float angle = 0.0f; // Переменная для вращения

    while (!spi_trans_done) { vTaskDelay(1); }
    spi_trans_done = false;

    if (!initialized) {
		framebuffer = ZB_open(LCD_H_RES, LCD_V_RES, ZB_MODE_5R6G5B, 0, NULL, NULL, NULL);
		    glInit(framebuffer);
        initialized = 1;

        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        // Увеличим Far Plane до 20.0, чтобы видеть горизонт дальше
		float aspect = (float)LCD_H_RES / (float)LCD_V_RES;
		glFrustum(-1.0 * aspect, 1.0 * aspect, -1.0, 1.0, 1.5, 20.0);
        
        glEnable(GL_LIGHTING);
        glEnable(GL_LIGHT0);
        glEnable(GL_DEPTH_TEST);
        glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
        
        GLfloat global_ambient[] = { 0.5f, 0.5f, 0.5f, 1.0f }; 
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, global_ambient);
		
		GLfloat light_diffuse[] = { 1.5f, 1.5f, 1.5f, 1.0f };  //  яркость белого
		//GLfloat light_specular[] = { 3.0f, 3.0f, 3.0f, 1.0f }; // Очень мощные блики
		        
		glLightfv(GL_LIGHT0, GL_DIFFUSE, light_diffuse);
		//glLightfv(GL_LIGHT0, GL_SPECULAR, light_specular);
    }

	glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    
    // Источник света
	GLfloat light_pos[] = { 0.0f, -0.5f, -2.0f, 1.0f }; 
    glLightfv(GL_LIGHT0, GL_POSITION, light_pos);
	
	// Реализация "шага" - по факту прыжка
	float wave = sinf(angle * 0.2f); 
	float jump_y = wave * 0.1f; // 0.1f — это высота прыжка (амплитуда)
	
	// --- 1. РИСУЕМ ГОРИЗОНТ (Сетку) ---
	static int total_steps = 0;
	static float floor_offset = 0.0f; 
	floor_offset += 0.1f; // Скорость движения
	if (floor_offset >= 1.0f) {
	    floor_offset -= 1.0f;
	    total_steps++; // Считаем, сколько целых квадратов проехали
	}
    glPushMatrix();
        glTranslatef(0, -1.5 + jump_y, -1.0); // Опускаем пол вниз и отодвигаем
        glDisable(GL_LIGHTING);      // Горизонт сделаем без теней для четкости
        
        glBegin(GL_QUADS);
		for (int z = 0; z < 15; z++) { // Глубина видимости
		    for (int x = -10; x < 10; x++) { // Ширина
		        
		        // Магия движения: добавляем offset к Z
		        float z_pos = (float)-z + floor_offset; 
		        float x_pos = (float)x;
				// Расчет затухания к горизонту (1.0 у ног, 0.0 вдали) - имитация света
	            float fade = 1.0f - ((float)z / 12.0f);
	            if (fade < 0) fade = 0;

		        // Чтобы цвета не "прыгали", привязываем их к целым координатам (z + целая часть пройденного пути)
		        // Но так как мы сбрасываем floor_offset, проще использовать фиксированную сетку:
				// Выбираем оттенки синего
	            if ((x + z + total_steps) % 2 == 0) {
	                // Темно-синий
	                glColor3f(0.05f * fade, 0.1f * fade, 0.4f * fade);
	            } else {
	                // Ярко-синий / Циановый
	                glColor3f(0.1f * fade, 0.3f * fade, 0.6f * fade);
	            }

		        // Рисуем квадрат
		        glVertex3f(x_pos,        0, z_pos);
		        glVertex3f(x_pos + 1.0f, 0, z_pos);
		        glVertex3f(x_pos + 1.0f, 0, z_pos - 1.0f);
		        glVertex3f(x_pos,        0, z_pos - 1.0f);
		    }
		}
        glEnd();
        glEnable(GL_LIGHTING);
    glPopMatrix();
	
	// --- 2. Рисуем куб ---
	typedef struct {
	    float x, y, z;
	} Vector3;
	// 8 вершин куба
    glPushMatrix();
        glTranslatef(0, 0.2 + jump_y, -3.2);
		glScalef(1.2, 1.2, 1.2);
        glRotatef(angle, 0, 1, 0);
        glRotatef(angle * 0.5, 1, 0, 0);
        
        glEnable(GL_COLOR_MATERIAL);
        glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);

        // Вершины и индексы куба (как в твоем коде)
        Vector3 vertices[8] = {
            {-0.5, -0.5,  0.5}, { 0.5, -0.5,  0.5}, { 0.5,  0.5,  0.5}, {-0.5,  0.5,  0.5},
            {-0.5, -0.5, -0.5}, { 0.5, -0.5, -0.5}, { 0.5,  0.5, -0.5}, {-0.5,  0.5, -0.5}
        };
        int indices[6][4] = {
            {0, 1, 2, 3}, {1, 5, 6, 2}, {5, 4, 7, 6}, {4, 0, 3, 7}, {3, 2, 6, 7}, {4, 5, 1, 0}
        };
        Vector3 normals[6] = {
            {0, 0, 1}, {1, 0, 0}, {0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}
        };
        float colors[6][3] = {
            {1,0,0}, {0,1,0}, {0,0,1}, {1,1,0}, {0,1,1}, {1,0,1}
        };

        glBegin(GL_QUADS);
        for (int i = 0; i < 6; i++) {
            glNormal3f(normals[i].x, normals[i].y, normals[i].z);
            glColor3f(colors[i][0], colors[i][1], colors[i][2]);
            for (int j = 0; j < 4; j++) {
                int idx = indices[i][j];
                glVertex3f(vertices[idx].x, vertices[idx].y, vertices[idx].z);
            }
        }
        glEnd();
    glPopMatrix();
	// Конец куба
	
	// Обновляем угол
	angle += 2.0f;

    // 4. Вывод (твой оптимизированный bswap)
	uint16_t *pixels = (uint16_t *)framebuffer->pbuf;
	    int total_pixels = LCD_H_RES * LCD_V_RES;
	    for (int i = 0; i < total_pixels; i++) {
	        pixels[i] = __builtin_bswap16(pixels[i]);
	    }
	    esp_lcd_panel_draw_bitmap(lcd_panel, 0, 0, LCD_H_RES, LCD_V_RES, pixels);
}

void app_main(void) {
    if (lcd_init() == ESP_OK) {
        ESP_LOGI(TAG, "TinyGL Initialized. Drawing...");
        
        while (1) {
            draw_cube_scene();
            vTaskDelay(pdMS_TO_TICKS(16)); // Примерно 60 FPS (если успеет)
			// log_memory_usage();
        }
    }
}