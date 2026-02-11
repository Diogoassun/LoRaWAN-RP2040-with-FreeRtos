/**
 * =====================================================================================
 * Main.cpp - Nó LoRaWAN com FreeRTOS no RP2040
 * =====================================================================================
 */

#include <stdio.h>
#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "hardware/pwm.h"
#include "pico/binary_info.h"

// Nossos Includes
#include "../includes/pluviometro.hpp"
#include "lorawan_task.h" // <--- A nova interface da Stack LoRaWAN

#define UART_PRINT_ID uart0
#define UART_PRINT_TX 0
#define UART_PRINT_RX 1
#define UART_PRINT_BAUD_RATE 9600

// Definição de Heap para o FreeRTOS
__attribute__((section(".rtos_heap"))) uint8_t ucHeap[configTOTAL_HEAP_SIZE];

// Protótipos
void vLoRaSenderTask(void *pvParameters);
void uart_config(void);

// Estruturas e Semáforos
typedef struct {
    char* print;
} SystemQueues_t;

SemaphoreHandle_t xLoRaInitSemaphore;

// Variáveis Globais do Sensor
extern uint slice_num; // Vindo do pluviometro.cpp

int main() {
    // 1. Inicialização de Hardware
    stdio_init_all();  
    uart_config();
    
    // Inicializa o sensor pluviômetro (GPIO e PWM)
    inicializa_sensor_pluviometro(SENSOR_HALL_PIN);

    // 2. Criação de Semáforos
    xLoRaInitSemaphore = xSemaphoreCreateBinary();
    if (xLoRaInitSemaphore == NULL) {
        printf("Erro ao criar semaforo!\n");
        while(1);
    }

    // 3. Criação das Tasks
    
    // TASK 1: Stack LoRaWAN (Prioridade ALTA)
    // Responsável pelo rádio, janelas de recepção e manter a conexão
    // O tamanho da pilha (2048) deve ser suficiente para a stack
    xTaskCreate(vLoRaWanTask, "LoRaStack", 2048, NULL, 4, NULL);

    // TASK 2: Leitura de Sensores e Envio (Prioridade MÉDIA)
    xTaskCreate(vLoRaSenderTask, "LoRaSender", 1024, NULL, 2, NULL);

    // Inicia o escalonador
    printf("Iniciando Scheduler FreeRTOS...\n");
    vTaskStartScheduler();

    while (1) {
        printf("Falha ao iniciar o scheduler do FreeRTOS.\n");
    }
    return 0;
}

/*
 * ===  TASK  ==========================================================================
 * Name:  vLoRaSenderTask
 * Description:  Lê sensores e envia via LoRaWAN periodicamente
 * =====================================================================================
*/
void vLoRaSenderTask(void *pvParameters){
    // Aguarda a Task LoRaWAN confirmar que o JOIN foi aceito pela rede
    printf("Sender: Aguardando Join LoRaWAN...\n");
    
    if (xSemaphoreTake(xLoRaInitSemaphore, portMAX_DELAY) == pdTRUE) {
        
        // Devolve o semáforo caso outras tasks precisem saber que conectou (opcional)
        xSemaphoreGive(xLoRaInitSemaphore);
        
        printf("Sender: Conectado! Iniciando loop de envio.\n");

        while (true) {
            /* PREPARAÇÃO DO PAYLOAD (BINÁRIO)
               Evitamos strings e floats para economizar bateria e airtime.
               Enviamos inteiros e convertemos de volta no servidor/dashboard.
            */
            uint8_t payload[4]; // 4 bytes totais
            
            // Simulação de Temperatura: 30.5 graus -> multiplicamos por 10 -> 305
            int16_t temp_int = 305; 
            
            // Precipitação: Contagem de pulsos (convertemos para mm no servidor)
            // Se 1 pulso = 0.35mm, enviamos apenas o numero de pulsos (uint16)
            uint16_t rain_count = pwm_get_counter(slice_num);

            // Montando o array de bytes (Big Endian - Padrão de Rede)
            payload[0] = (temp_int >> 8) & 0xFF;   // Temp High Byte
            payload[1] = temp_int & 0xFF;          // Temp Low Byte
            payload[2] = (rain_count >> 8) & 0xFF; // Rain High Byte
            payload[3] = rain_count & 0xFF;        // Rain Low Byte

            // Envia para a fila da Stack LoRaWAN
            printf("Sender: Enviando dados (Rain Count: %d)...\n", rain_count);
            LoRaWan_Send(payload, sizeof(payload));

            // Delay entre envios
            // ATENÇÃO: Em LoRaWAN, respeite o Duty Cycle. 
            // 60 segundos é um bom tempo para testes, mas para produção use tempos maiores (ex: 5 min)
            vTaskDelay(pdMS_TO_TICKS(60000));
        }
    }
}

/*
 * ===  FUNCTION  ======================================================================
 * Name:  uart_config
 * Description:  Configura UART para debug
 * =====================================================================================
*/
void uart_config(void) {
  gpio_put(UART_PRINT_TX, 0);
  uart_init(UART_PRINT_ID, UART_PRINT_BAUD_RATE);
  gpio_set_function(UART_PRINT_TX, GPIO_FUNC_UART);
  // Não esqueça de configurar o RX se for receber comandos via UART
  gpio_set_function(UART_PRINT_RX, GPIO_FUNC_UART);
}