// Fallout 4 1.11.290.0 uses this menu, console parser and inventory layout.
// The Switch command table points AddItem at a no-op. Use the game's existing
// inventory routine for player.additem while keeping the game's console UI.
enum {
    FO4_CONSOLE_EXECUTE = 0x185387c,
    FO4_CONSOLE_NAME = 0x87db80,
    FO4_SEND_UI_MESSAGE = 0xc8410,
    FO4_CONSOLE_LOG = 0x30e4458,
    FO4_CONSOLE_PRINT = 0x582e34,
    FO4_UI_QUEUE = 0x30d4420,
    FO4_GET_PLAYER = 0x18d9020,
    FO4_LOOKUP_FORM = 0x14aa8,
    FO4_ADD_INVENTORY = 0x44f4f4,
};

static void fallout_console_print(uint8_t *base, const char *message) {
    void *log = *(void **)(base + FO4_CONSOLE_LOG);
    void (*print)(void *, const char *, ...) = (void *)(base + FO4_CONSOLE_PRINT);
    if (log) print(log, "%s", message);
}

static void fallout_console_add_item(uint8_t *base, const char *line) {
    static const char name[] = "player.additem";
    size_t n = sizeof name - 1;
    while (*line == ' ' || *line == '\t') line++;
    if (strncasecmp(line, name, n) || (line[n] != ' ' && line[n] != '\t')) return;
    const char *args = line + n;
    while (*args == ' ' || *args == '\t') args++;
    char *end;
    errno = 0;
    unsigned long id = strtoul(args, &end, 16);
    if (errno || end == args || !id || id > UINT32_MAX || *args == '-' || (*end && *end != ' ' && *end != '\t')) {
        fallout_console_print(base, "Usage: player.additem <hex form ID> [count]");
        return;
    }
    while (*end == ' ' || *end == '\t') end++;
    long count = 1;
    if (*end) {
        args = end;
        count = strtol(args, &end, 10);
        while (*end == ' ' || *end == '\t') end++;
        if (errno || end == args || *end || count < 1 || count > INT32_MAX) {
            fallout_console_print(base, "Usage: player.additem <hex form ID> [count]");
            return;
        }
    }

    void *(*get_player)(void) = (void *)(base + FO4_GET_PLAYER);
    void *(*lookup_form)(uint32_t) = (void *)(base + FO4_LOOKUP_FORM);
    void *player = get_player();
    uint8_t *form = lookup_form((uint32_t)id);
    if (!player || !form) {
        fallout_console_print(base, "No loaded player or matching form ID.");
        return;
    }
    void **methods = *(void ***)form;
    unsigned (*is_bound_object)(void *) = methods[0x178 / sizeof(void *)];
    if (form[0x1a] == 0x38 || form[0x1a] == 0x5e || !(is_bound_object(form) & 1)) {
        fallout_console_print(base, "Form ID must identify an inventory item.");
        return;
    }

    // The inventory application routine iterates 0x50-byte item entries.
    struct {
        void *form, *source;
        int32_t quantity;
        uint32_t reserved;
        uint64_t defaults[2];
        float condition;
        uint8_t extra[0x24];
    } item = {.form = form, .quantity = (int32_t)count, .condition = 1.0f};
    struct {
        void *allocator, *items;
        uint32_t capacity, count;
    } inventory = {.items = &item, .capacity = 1, .count = 1};
    _Static_assert(sizeof item == 0x50 && offsetof(typeof(item), condition) == 0x28, "Fallout inventory entry");
    _Static_assert(sizeof inventory == 0x18, "Fallout inventory array");
    void (*add_items)(void *, void *, bool, void *) = (void *)(base + FO4_ADD_INVENTORY);
    add_items(player, &inventory, false, NULL);

    char message[96];
    snprintf(message, sizeof message, "Added %ld of form %08lX to the player.", count, id);
    fallout_console_print(base, message);
}
