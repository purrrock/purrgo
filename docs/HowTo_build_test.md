cmake --preset stm32u5-release -DPURRGO_HW_TEST=STOP_FLOOR -DPURRGO_HWTEST_FLOOR_RELEASE=31

cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_STAGE3_BATT_PERIOD_S=60"

cmake --build --preset stm32u5-release

Чтобы временно развернуть проект на конкретном коммите в отдельной папке и не трогать текущую работу, используйте команду

git worktree add --detach ../temp-check a1b2c3d

Она создаёт независимый рабочий каталог с нужной версией кода, при этом история и файлы в вашей основной директории остаются нетронутыми.

Удалите временный каталог после проверки. Вернитесь в основной репозиторий и корректно удалите рабочее дерево:
git worktree remove ../temp-check
(Если в процессе проверки во временной папке появились неотслеживаемые файлы или изменения, добавьте флаг --force)

cmake --preset Release -DCMAKE_C_FLAGS="-DPURRGO_DUMP_CLK=1 -DPURRGO_STAGE2_WAKE_MS=1000"