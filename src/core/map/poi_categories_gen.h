/* Сгенерировано tools/map-compiler/gen_poi_categories.py - не править вручную.
 * Источники: tools/map-compiler/features.csv (колонка SearchCategory) и
 * tools/map-compiler/poi_categories.csv (порядок и названия). Бит маски = код Type - 128. */
#ifndef PURRGO_POI_CATEGORIES_GEN_H
#define PURRGO_POI_CATEGORIES_GEN_H

static const poi_category_t k_categories[] = {
    { "Жильё / Lodging", 0x000000E0800000C0ULL },   /* 134 135 159 165 166 167 */
    { "Еда и напитки / Food", 0x0000000000200020ULL },   /* 133 149 */
    { "Магазины / Shops", 0x0000000300001F08ULL },   /* 131 136 137 138 139 140 160 161 */
    { "Здоровье / Health", 0x0000000000000010ULL },   /* 132 */
    { "Вода / Water", 0x0000000000008000ULL },   /* 143 */
    { "Туалеты, душ / Toilets", 0x0000000000404000ULL },   /* 142 150 */
    { "АЗС / Fuel", 0x0000000000020000ULL },   /* 145 */
    { "Транспорт / Transport", 0x00000000000C0000ULL },   /* 146 147 */
    { "Банки и банкоматы / Money", 0x0000000000800000ULL },   /* 151 */
    { "Экстренные / Emergency", 0x0000000010000004ULL },   /* 130 156 */
    { "Интересное / Sights", 0x0000001C26002000ULL },   /* 141 153 154 157 162 163 164 */
    { "Перевалы, броды / Passes", 0x0000000008010000ULL },   /* 144 155 */
    { "Населённые пункты / Towns", 0x0000000000000003ULL },   /* 128 129 */
};

#endif /* PURRGO_POI_CATEGORIES_GEN_H */
