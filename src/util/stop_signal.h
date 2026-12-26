/*
	stop_signal.h — signals that ask the program to end, so that it can flush its disks
*/
#pragma once

// SIGTERM, SIGHUP and SIGINT, or closing the console on Windows.  The first one makes
// ExitIfStopped() end the program, the second one ends it at once.  A signal that
// something else handles already, or that is ignored, as with nohup, is left alone.
void InstallStopSignals();

// Exits with 128 + the number of the signal, as a shell reports it.  For the main
// thread, several times per second.
void ExitIfStopped();
