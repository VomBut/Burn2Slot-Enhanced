#pragma once
#include <nds.h>
#include <stdio.h>
#include <cstdarg>
void initGraphics();
void printTop(const char* str, ...);
int printBottom(const char* str,...);
void setSingleScreen(bool single);
bool singleScreen();
void toggleScreens();

unsigned screenSwitchCount();
bool russianUi();
void toggleLanguage();
const char* tr(const char* ru,const char* en);
