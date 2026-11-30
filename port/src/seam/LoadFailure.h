#pragma once
// Cross-TU hook: Classes/FileManager.cpp reports a corrupt/truncated .eden load failure here (a
// NEW call site into a seam file, not a --wrap -- see LoadFailure.cpp's header).
extern "C" void eden_report_load_failure(const char* world_file_name, const char* reason);
// Queried by World::loadWorld (Classes/World.cpp) so a failed FileManager::loadWorld() doesn't get
// treated as a successful one -- see that call site's comment for why this check exists.
extern "C" int eden_load_failed(void);
