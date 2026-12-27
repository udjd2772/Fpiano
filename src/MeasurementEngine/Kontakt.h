#pragma once
#include "MeasurementEngine/Mapping.h"

namespace sfim {

/** Reads the key/velocity mapping of an unencrypted Kontakt instrument (.nki), versions 1 to 7,
    including monoliths. Samples stored inside a monolith are unpacked into cacheDirectory
    (empty = a folder under the system temporary directory). Protected content is refused,
    never decrypted. Appends to out. */
bool importKontakt(const std::string& nkiPath, std::vector<SampleRef>& out, std::vector<std::string>& warnings,
                   std::string& error, const std::string& cacheDirectory = {});

} // namespace sfim
