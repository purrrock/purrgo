Прошивка purrgostm32 (из каталога purrgostm32; нужен arm-none-eabi-gcc):

cmake --preset Release
cmake --build --preset Release

Предупреждения проекта как ошибки (как в CI): cmake --preset Release -DPURRGO_WERROR=ON

Опции сборки передаются через CMAKE_C_FLAGS, например:
cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_IWDG_TIMEOUT_S=0"      # IWDG не запускается (отладка с остановкой)
cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_FRAME_PROFILE=1"       # профилировка кадра и стека (app_main.h)
cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_FI=PURRGO_FI_HANG"      # внедрение отказа через 20 с (HANG, HARDFAULT, STOP_NO_ALARM, watchdog.h)
cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_WAKE_DIAG=1"            # строка "Stop2 wake" после каждого сна дольше 1 с
cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_LOAD_PROFILE=1"          # раз в 60 с строки "Load:" и "Run:" - доли Run / Sleep / Stop 2 и Run по источникам (loadmon.h); для замеров -DPURRGO_LOAD_REPORT_S=20
cmake --preset Release -DPURRGO_LOG_LEVEL=3                              # уровень лога ядра 0..4

Host-тесты драйверов и портов прошивки (нужны gcc, dosfstools, mtools):

purrgostm32/tests/run.sh

Чтобы временно развернуть проект на конкретном коммите в отдельной папке и не трогать текущую работу, используйте команду

git worktree add --detach ../temp-check a1b2c3d

Она создаёт независимый рабочий каталог с нужной версией кода, при этом история и файлы в вашей основной директории остаются нетронутыми.

Удалите временный каталог после проверки. Вернитесь в основной репозиторий и корректно удалите рабочее дерево:
git worktree remove ../temp-check
(Если в процессе проверки во временной папке появились неотслеживаемые файлы или изменения, добавьте флаг --force)
