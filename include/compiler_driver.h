#pragma once

// Execute one compiler request; owns and releases all request-local storage.
// The executable and persistent worker transports use this same entry point.
int compile_request(int argc, char** argv);
