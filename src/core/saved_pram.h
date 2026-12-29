/*
	saved_pram.h — keeps the PRAM of the Mac that runs, as the battery of a real one does

	In the folder of the machine, see config/pram_file.h, or in the file of --pram.
*/

#pragma once

// Before the Mac starts
void LoadPram();
// Once per tick: writes the file soon after a change, so that a crash loses nothing
void SavePramAfterChange();
// A checkpoint was restored: the file has what the Mac did after it
void PramWentBack();
