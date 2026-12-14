#include "pico/stdlib.h"
#include <stdio.h>
#include <stdlib.h>

int main() {
  // Инициализируем стандартный ввод-вывод (включая USB CDC)
  stdio_init_all();

  // Небольшая задержка, чтобы USB успел инициализироваться при старте
  sleep_ms(2000);

  int counter = 0;

  while (true) {
    // Генерируем число (замените на чтение АЦП или датчика)
    int value = rand() % 1000;

    // Отправляем число с переносом строки \n
    printf("%d\n", value);

    // Задержка 100 мс (10 значений в секунду)
    sleep_ms(100);
  }

  return 0;
}
