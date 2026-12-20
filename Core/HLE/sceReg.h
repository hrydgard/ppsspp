#pragma once

class PointerWrap;

void Register_sceReg();
void Register_sceReg_driver();

void __RegInit();
void __RegShutdown();
void __RegDoState(PointerWrap &p);
