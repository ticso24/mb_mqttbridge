/*
 * Copyright (c) 2020 Bernd Walter Computer Technology
 * http://www.bwct.de
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of the author nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 */

#ifndef MAIN
#define MAIN

#include <bwctmb/bwctmb.h>
using namespace bwct;

#include <mosquitto.h>
#include "mqtt.h"

#ifndef timespecsub
#define timespecsub(tsp, usp, vsp)                                      \
        do {                                                            \
                (vsp)->tv_sec = (tsp)->tv_sec - (usp)->tv_sec;          \
                (vsp)->tv_nsec = (tsp)->tv_nsec - (usp)->tv_nsec;       \
                if ((vsp)->tv_nsec < 0) {                               \
                        (vsp)->tv_sec--;                                \
                        (vsp)->tv_nsec += 1000000000L;                  \
                }                                                       \
        } while (0)
#endif

#ifndef MB_MQTTBRIDGE_VERSION
#define MB_MQTTBRIDGE_VERSION "0.9"
#endif

int main(int argc, char *argv[]);
void usage(void);
void siginit(void);
void sighandler(int sig);

extern AArray<AArray<void (*)(Modbus& mb, Array<MQTT::RXbuf>& rxbuf, JSON& mqtt_data, uint8_t address, const String& maintopic, AArray<String>& devdata, JSON& dev_cfg)>> devfunctions;

float reg_to_f (uint16_t d0, uint16_t d1);
String d_to_s(double val, int digits = 3);
// a JSON number, null for NaN and Inf, which JSON can not represent
JSON d_to_json(double val, int digits = 3);
void empty(Modbus& mb, Array<MQTT::RXbuf>& rxbuf, JSON& mqtt_data, uint8_t address, const String& maintopic, AArray<String>& devdata, JSON& dev_cfg);

// calls func with the parsed JSON of each command sent to maintopic/cmd;
// a command that can not be parsed or processed is logged and skipped, so
// the following commands are still executed, as is an exception response
// of the device; a missing or broken Modbus answer is passed on, the device
// is not reachable then
template <class F>
void
for_each_cmd(Array<MQTT::RXbuf>& rxbuf, const String& maintopic, F func)
{
	const String cmdtopic = maintopic + "/cmd";
	for (const auto& rx : rxbuf) {
		if (rx.topic != cmdtopic) {
			continue;
		}
		try {
			JSON json;
			if (!json.parse(rx.message)) {
				throw Error("empty command");
			}
			func(json);
		} catch (Modbus::Error& e) {
			if (e.get_errno() == 0) {
				throw;
			}
			syslog(LOG_WARNING, "%s: command failed: %s", maintopic.c_str(), e.what());
		} catch (std::exception& e) {
			syslog(LOG_WARNING, "%s: command ignored: %s", maintopic.c_str(), e.what());
		}
	}
}

#endif /* MAIN */
