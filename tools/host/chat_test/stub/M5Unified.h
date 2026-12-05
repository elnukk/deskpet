#pragma once
struct StubM5 { struct config_t {}; config_t config() { return {}; } void begin(config_t) {} void update() {} };
extern StubM5 M5;
