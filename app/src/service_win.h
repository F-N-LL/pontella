#pragma once
// Shared between Pontella and its display service
// Service, pipe and driver names kept for compatibility with existing Windows installations
#define PONTELLA_SERVICE L"PontellaPantallas"
#define PONTELLA_PIPE L"\\\\.\\pipe\\PontellaPantallas"
#define PONTELLA_DRIVER L"MttVDD" // the ID it creates it with; a user-installed one is "Root\MttVDD"
