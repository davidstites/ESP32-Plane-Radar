#pragma once

#include <metar_parse/metar_parser.h>

#include <cstddef>

namespace services::metar {

/** Create the internal lock. Call once before any fetch/category lookup. */
void init();

/**
 * Fetch the latest flight category for each airport (ICAO ids) from aviationweather.gov
 * and publish them for category(). Opens and closes its own TLS session. Returns false on
 * any failure, leaving the previously published categories in place.
 */
bool fetch(const char* const* icaos, size_t count);

/**
 * Ask which of these airports have a METAR weather station, skipping any asked about before
 * (airports do not move, so each is looked up once until the location changes). Opens and closes its own
 * TLS session, and none at all when nothing is new. Returns false on any failure; the ids
 * stay unasked, so a later call retries them.
 */
bool fetchSites(const char* const* icaos, size_t count);

/** Forget every station lookup: call when the location changes. */
void resetSites();

/**
 * True for an airport that has a METAR station but no report fresh enough to color a dot:
 * the station is offline, or the weather feed has gone stale. False until the first METAR
 * refresh lands, and for airports with no weather station at all.
 */
bool noRecentReport(const char* icao);

/** Latest category for an ICAO id; kUnknown when there is no recent report for it. */
metar_parse::Category category(const char* icao);

}  // namespace services::metar
