/*
 * secrets.example.h — ШАБЛОН с учётными данными Wi-Fi.
 *
 * Как использовать:
 *   1. Скопируйте этот файл рядом и переименуйте в secrets.h
 *   2. Впишите свои SSID и пароль ниже
 *   3. Файл secrets.h не попадёт в git (он в .gitignore)
 */

#pragma once

#define WIFI_SSID     "ВАШ_WIFI"
#define WIFI_PASSWORD "ВАШ_ПАРОЛЬ"

// Пароль для OTA-прошивки по Wi-Fi (оставьте пустым "" чтобы без пароля)
#define OTA_PASSWORD  "plants-ota"
