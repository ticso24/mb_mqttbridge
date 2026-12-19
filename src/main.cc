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

#include "main.h"
#include <bwctmb/bwctmb.h>
#include <mosquitto.h>
#include <bwctmb/mbdevice.h>
#include "mqtt.h"

static std::shared_ptr<JSON> config;
static MQTT main_mqtt;

void
siginit()
{
	struct sigaction sa;

	sa.sa_handler = sighandler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	sigaction(SIGPIPE, &sa, NULL);
}

void
sighandler(int sig)
{

	switch (sig) {
		case SIGPIPE:
		break;
		default:
		break;
	}
}

static String
cfg_str(const JSON& cfg, const String& name, const String& def = "")
{
	if (!cfg.contains(name) || cfg[name].is_null()) {
		return def;
	}
	if (cfg[name].is_number()) {
		return cfg[name].get_numstr();
	}
	String ret = cfg[name];
	return ret;
}

void*
ModbusLoop(void * arg)
{
	Array<AArray<String>> devdata;
	int64_t bus = *(int64_t*)arg;
	delete (int64_t*)arg;

	auto my_config = config;
	JSON& cfg = *my_config.get();
	JSON& bus_cfg = cfg["modbuses"][bus];
	String host = bus_cfg["host"];
	String port = bus_cfg["port"];
	String threadname = String() + "mb[" + host + "]@" + port;
	pthread_setname_np(pthread_self(), threadname.c_str());
	Modbus mb(host, port);
	if (bus_cfg.contains("ignore_sequence")) {
		bool ignore_sequence;
		ignore_sequence = bus_cfg["ignore_sequence"];
		mb.set_ignore_sequence(ignore_sequence);
	}

	Array<MQTT> dev_mqtts;
	Array<struct timespec> lasttime;
	// after an error the device is not polled before retrytime, the other
	// devices on the bus are not delayed by it; the delay doubles with each
	// failed attempt (1, 2, 4, 8s), as a device without any answer costs all
	// retries with their timeouts each time, but stays short, a timeout may
	// have other reasons than a dead device
	const int max_retrydelay = 8;
	Array<struct timespec> retrytime;
	SArray<int> retrydelay;
	// identification, device file and state of each device
	std::map<int64_t, std::unique_ptr<ModbusDevice>> devices;

	for (int64_t dev = 0; dev <= bus_cfg["devices"].get_array().max; dev++) {
		clock_gettime(CLOCK_MONOTONIC, &lasttime[dev]);
	}

	for(;;) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);

		for (int64_t dev = 0; dev <= bus_cfg["devices"].get_array().max; dev++) {
			JSON& dev_cfg = bus_cfg["devices"][dev];
			JSON mqtt_data;
			{
				AArray<JSON> tmp;
				mqtt_data = tmp;
			}
			int qos = 0;
			if (dev_cfg.contains("qos")) {
				qos = dev_cfg["qos"].get_numstr().getll();
			}

			String maintopic = dev_cfg["maintopic"];
			uint8_t address = dev_cfg["address"].get_numstr().getll();
			if (!dev_mqtts.exists(dev)) {
				MQTT& mqtt = dev_mqtts[dev];
				JSON& mqtt_cfg = cfg["mqtt"];
				String id = cfg_str(mqtt_cfg, "id");
				if (!id.empty()) {
					id += S + "[" + host + "]" + port + "/" + address;
				}
				mqtt.id = id;
				mqtt.host = cfg_str(mqtt_cfg, "host", "localhost");
				mqtt.port = cfg_str(mqtt_cfg, "port", "1883").getll();
				mqtt.username = cfg_str(mqtt_cfg, "username");
				mqtt.password = cfg_str(mqtt_cfg, "password");
				mqtt.maintopic = maintopic;
				mqtt.rxbuf_enable = true;
				mqtt.connect();
			};
			MQTT& mqtt = dev_mqtts[dev];
			if (retrytime[dev].tv_sec != 0) {
				struct timespec timespecdiff;
				timespecsub(&retrytime[dev], &now, &timespecdiff);
				if (timespecdiff.tv_sec >= 0) {
					continue;
				}
				retrytime[dev].tv_sec = 0;
				retrytime[dev].tv_nsec = 0;
			}
			try {
				auto& device = devices[dev];
				if (device == nullptr) {
					device.reset(new ModbusDevice(address, dev_cfg, maintopic));
				}
				device->identify(mb);
				const String& vendor = device->vendor;
				const String& product = device->product;
				const DeviceDesc* desc = device->desc.get();
				if (!product.empty() && !vendor.empty() && desc == NULL) {
					// no device file for this device: skip it without throwing,
					// the catch below would sleep and block the whole bus
					if (!devdata[dev].contains("unsupported")) {
						devdata[dev]["unsupported"] = "1";
						syslog(LOG_WARNING, "%s: no device file for %s %s, device ignored",
						    maintopic.c_str(), vendor.c_str(), product.c_str());
						lasttime[dev].tv_sec = 0;
						lasttime[dev].tv_nsec = 0;
					}
					// report status at a low rate only
					struct timespec timespecdiff;
					timespecsub(&now, &lasttime[dev], &timespecdiff);
					if (timespecdiff.tv_sec >= 60 || lasttime[dev].tv_sec == 0) {
						mqtt.publish(maintopic + "/status", "offline", false, false, qos);
						lasttime[dev] = now;
					}
					continue;
				}
				if (devdata[dev]["maintopic"].empty()) {
					// at this stage we know the device and can handle incoming data
					devdata[dev]["maintopic"] = maintopic;
					if (desc != NULL) {
						// only subscribe, if we can handle commands
						mqtt.subscribe(maintopic + "/cmd");
					}
				}
				bool poll = true;
				double intervall = 1.0;
				if (dev_cfg.contains("min_pollintervall")) {
					String tmp = dev_cfg["min_pollintervall"].get_numstr();
					intervall = (double)tmp.getd();
				}
				struct timespec timespecdiff;
				timespecsub(&now, &lasttime[dev], &timespecdiff);
				double timediff = (double)(timespecdiff.tv_sec) + (double)(timespecdiff.tv_nsec) / 1000000000;
				if (timediff < intervall) {
					poll = false;
				}
				if (poll) {
					mqtt_data["vendor"] = vendor;
					mqtt_data["product"] = product;
					mqtt_data["version"] = device->version;
					if (desc != NULL) {
						auto rxbuf = mqtt.get_rxbuf();
						for_each_cmd(rxbuf, maintopic, [&](JSON& json) {
							device->command(mb, json);
						});
						device->poll(mb, mqtt_data);
					}
					{
						struct timespec tp;
						clock_gettime(CLOCK_REALTIME_FAST, &tp);
						time_t uts_time = tp.tv_sec;
						String date_str;
						{
							char buf[256];

							struct tm stm;
							localtime_r(&uts_time, &stm);
							strftime(buf, 256 - 1, "%Y-%m-%dT%H:%M:%S%z", &stm);
							date_str = buf;
						}
						mqtt_data["time"] = date_str;
					}
					mqtt.publish(maintopic + "/data", mqtt_data.generate(), false, false, qos);
					mqtt.publish(maintopic + "/status", "online", false, false, qos);
					lasttime[dev] = now;
					retrydelay[dev] = 0;
				}
			} catch(...) {
				mqtt.publish(maintopic + "/status", "offline", false, false, qos);
				retrydelay[dev] = (retrydelay[dev] == 0) ? 1 : std::min(retrydelay[dev] * 2, max_retrydelay);
				clock_gettime(CLOCK_MONOTONIC, &retrytime[dev]);
				retrytime[dev].tv_sec += retrydelay[dev];
			}
		}

		usleep(10000); // sleep 10ms
	}

	return NULL;
}

int
main(int argc, char *argv[]) {
	String configfile = "/usr/local/etc/mb_mqttbridge.json";
	String pidfile = "/var/run/mb_mqttbridge.pid";

	openlog(argv[0], LOG_PID, LOG_LOCAL0);

	int ch;
	bool debug = false;

	while ((ch = getopt(argc, argv, "c:dp:")) != -1) {
		switch (ch) {
		case 'c':
			configfile = optarg;
			break;
		case 'd':
			debug = true;
			break;
		case 'p':
			pidfile = optarg;
			break;
		case '?':
			default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	// read and check the config before daemonizing, so that errors are
	// still visible and a relative config path still works
	try {
		File f;
		f.open(configfile, O_RDONLY);
		String json(f);
		config.reset(new(JSON));
		config->parse(json);
	} catch (std::exception& e) {
		fprintf(stderr, "failed to read config %s: %s\n", configfile.c_str(), e.what());
		syslog(LOG_ERR, "failed to read config %s: %s", configfile.c_str(), e.what());
		exit(1);
	}

	auto my_config = config;
	JSON& cfg = *my_config.get();

	if (!cfg.contains("mqtt")) {
		fprintf(stderr, "no mqtt setup in config\n");
		syslog(LOG_ERR, "no mqtt setup in config");
		exit(1);
	}
	if (!cfg.contains("modbuses")) {
		fprintf(stderr, "no modbus setup in config\n");
		syslog(LOG_ERR, "no modbus setup in config");
		exit(1);
	}

	// load and check all device files before daemonizing, errors are
	// still visible then
	try {
		// shipped files first, local ones may replace or extend them
		std::vector<String> dirs = devicefiles_default_dirs();
		if (cfg.contains("device_dir")) {
			dirs.clear();
			const JSON& dd = cfg["device_dir"];
			if (dd.is_array()) {
				for (const auto& d : dd.get_array()) {
					dirs.push_back(d.get_str());
				}
			} else {
				dirs.push_back(dd.get_str());
			}
		}
		devicefiles_load_dirs(dirs);
		for (const auto& bus : cfg["modbuses"].get_array()) {
			if (!bus.contains("devices")) {
				continue;
			}
			for (const auto& dev : bus["devices"].get_array()) {
				if (dev.contains("device_file")) {
					devicefile_load(dev["device_file"].get_str());
				}
			}
		}
	} catch (std::exception& e) {
		fprintf(stderr, "%s\n", e.what());
		syslog(LOG_ERR, "%s", e.what());
		exit(1);
	}

	if (!debug) {
		if (daemon(0, 0) != 0) {
			syslog(LOG_ERR, "daemon failed: %s", strerror(errno));
			exit(1);
		}
	}

	// write pidfile
	try {
		pid_t pid;
		pid = getpid();
		File pfile;
		pfile.open(pidfile, O_RDWR | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
		pfile.write(String(pid) + "\n");
		pfile.close();
	} catch (std::exception& e) {
		syslog(LOG_ERR, "failed to write pidfile %s: %s", pidfile.c_str(), e.what());
	}

	mosquitto_lib_init();

	{
		JSON& mqtt_cfg = cfg["mqtt"];
		main_mqtt.id = cfg_str(mqtt_cfg, "id");
		main_mqtt.host = cfg_str(mqtt_cfg, "host", "localhost");
		main_mqtt.port = cfg_str(mqtt_cfg, "port", "1883").getll();
		main_mqtt.username = cfg_str(mqtt_cfg, "username");
		main_mqtt.password = cfg_str(mqtt_cfg, "password");
		String maintopic = cfg_str(mqtt_cfg, "maintopic", "mb_mqttbridge");
		main_mqtt.maintopic = maintopic;
		main_mqtt.rxbuf_enable = true;
		main_mqtt.autoonline = true;
		main_mqtt.connect();
		String willtopic = maintopic + "/status";
		main_mqtt.publish(willtopic, "online", true);
		JSON mqtt_data;
		{
			AArray<JSON> tmp;
			mqtt_data = tmp;
		}
		mqtt_data["product"] = String("mb_mqttbridge");
		mqtt_data["version"] = String(MB_MQTTBRIDGE_VERSION);
		main_mqtt.publish(maintopic + "/data", mqtt_data.generate(), true);
	}

	// start poll loops
	JSON& modbuses = cfg["modbuses"];
	for (int64_t bus = 0; bus <= modbuses.get_array().max; bus++) {
		int64_t* busno = new(int64_t);
		*busno = bus;
		pthread_t modbus_thread;
		pthread_create(&modbus_thread, NULL, ModbusLoop, busno);
		pthread_detach(modbus_thread);
	}

	for (;;) {
		sleep(10);
	}
	return 0;
}

void
usage(void) {

	printf("usage: mb_mqttbridge [-d] [-c configfile] [-p pidfile]\n");
	exit(1);
}

