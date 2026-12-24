//Settings of our modules: numbers in User\settings.json beside WA.exe, one object per module, as { "zoom": { "off": 1 } }.
//Nothing of ours is kept in the registry.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace WkSettings {
inline std::string Load() {
    char Path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, Path, MAX_PATH);
    char* Slash = strrchr(Path, '\\');
    if (!Slash) return {};
    strcpy_s(Slash, Path + MAX_PATH - Slash, "\\User\\settings.json");
    std::string Text;
    FILE* F = nullptr;
    if (fopen_s(&F, Path, "rb") != 0 || !F) return Text;
    char Buffer[4096];
    for (size_t Got; (Got = fread(Buffer, 1, sizeof(Buffer), F)) > 0;) Text.append(Buffer, Got);
    fclose(F);
    return Text;
}

inline const char* SkipSpace(const char* P) {
    while (*P == ' ' || *P == '\t' || *P == '\r' || *P == '\n') ++P;
    return P;
}

//P is at an opening quote; returns the position after the closing one, or null.
inline const char* SkipString(const char* P) {
    for (++P; *P && *P != '"'; ++P)
        if (*P == '\\' && P[1]) ++P;
    return *P ? P + 1 : nullptr;
}

//Returns the position after the JSON value at P, or null when the text ends inside it.
inline const char* SkipValue(const char* P) {
    if (*P == '"') return SkipString(P);
    if (*P != '{' && *P != '[') {
        while (*P && *P != ',' && *P != '}' && *P != ']') ++P;
        return P;
    }
    int Depth = 0;
    while (*P) {
        if (*P == '"') {
            P = SkipString(P);
            if (!P) return nullptr;
            continue;
        }
        if (*P == '{' || *P == '[') ++Depth;
        if ((*P == '}' || *P == ']') && --Depth == 0) return P + 1;
        ++P;
    }
    return nullptr;
}

//P is at an object's opening brace; returns where the value of member Name starts, or null.
inline const char* FindMember(const char* P, const char* Name) {
    size_t Length = strlen(Name);
    P = SkipSpace(P + 1);
    while (*P == '"') {
        const char* End = SkipString(P);
        if (!End) return nullptr;
        bool bMatch = static_cast<size_t>(End - P) == Length + 2 && memcmp(P + 1, Name, Length) == 0;
        P = SkipSpace(End);
        if (*P != ':') return nullptr;
        P = SkipSpace(P + 1);
        if (bMatch) return P;
        P = SkipValue(P);
        if (!P) return nullptr;
        P = SkipSpace(P);
        if (*P != ',') return nullptr;
        P = SkipSpace(P + 1);
    }
    return nullptr;
}
}

//The number (or true/false as 1/0) at Section.Name in the settings file, Fallback when it is not there.
inline int WkSetting(const char* Section, const char* Name, int Fallback) {
    std::string Text = WkSettings::Load();
    const char* P = Text.c_str();
    if (Text.compare(0, 3, "\xEF\xBB\xBF") == 0) P += 3;
    P = WkSettings::SkipSpace(P);
    const char* Object = *P == '{' ? WkSettings::FindMember(P, Section) : nullptr;
    const char* Value = Object && *Object == '{' ? WkSettings::FindMember(Object, Name) : nullptr;
    if (!Value) return Fallback;
    if (strncmp(Value, "true", 4) == 0) return 1;
    if (strncmp(Value, "false", 5) == 0) return 0;
    char* End = nullptr;
    double Number = strtod(Value, &End);
    return End == Value ? Fallback : static_cast<int>(Number);
}
