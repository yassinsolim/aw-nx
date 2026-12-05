#pragma once
// A stand-in for the header the recompiler writes beside its code: the extent
// of an image the checks make up (tests/guest_form_test.cpp). Nothing here is
// from a game.
#ifndef PPC_CONFIG_H_INCLUDED
#define PPC_CONFIG_H_INCLUDED

#define PPC_IMAGE_BASE 0x82000000ull
#define PPC_IMAGE_SIZE 0x100000ull
#define PPC_CODE_BASE 0x82000000ull
#define PPC_CODE_SIZE 0x10000ull

#endif
