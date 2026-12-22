/* Assembles component bundles from the fixture library in a private home directory. */
#ifndef LINUX_GATE_AUFIXTURES_H
#define LINUX_GATE_AUFIXTURES_H
#include "../fixtures/fixtures.h"
#include <copyfile.h>
#include <mach-o/dyld.h>
#include <removefile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>

struct FixtureComponent
{
	const char *type, *subtype, *name, *factory;
	int version;
	const char* extra = "";
};

inline std::string fixtureDirectory()
{
	char path[4096];
	uint32_t size = sizeof(path);
	_NSGetExecutablePath(path, &size);
	std::string rv = path;
	return rv.substr(0, rv.rfind('/'));
}

inline void makePath(const std::string& path)
{
	for (size_t i = 1; (i = path.find('/', i)) != std::string::npos; i++)
		mkdir(path.substr(0, i).c_str(), 0755);
	mkdir(path.c_str(), 0755);
}

inline void writeText(const std::string& path, const std::string& text)
{
	FILE* f = fopen(path.c_str(), "w");
	if (f)
	{
		fwrite(text.data(), 1, text.size(), f);
		fclose(f);
	}
}

/* Must run before anything asks for Audio Components */
inline std::string privateHome()
{
	static std::string home;
	if (home.empty())
	{
		char dir[] = "/tmp/aufixture.XXXXXX";
		home = mkdtemp(dir);
		setenv("HOME", dir, 1);
	}
	return home;
}

inline std::string componentList(const FixtureComponent* components, size_t count, const char* manufacturer = "Lgat")
{
	std::string rv = "<key>AudioComponents</key><array>";
	for (size_t i = 0; i < count; i++)
	{
		const FixtureComponent& c = components[i];
		rv += std::string("<dict><key>type</key><string>") + c.type + "</string><key>subtype</key><string>" + c.subtype
			+ "</string><key>manufacturer</key><string>" + manufacturer + "</string><key>name</key><string>" + c.name
			+ "</string><key>version</key><integer>" + std::to_string(c.version) + "</integer>"
			+ (c.factory ? std::string("<key>factoryFunction</key><string>") + c.factory + "</string>" : std::string()) + c.extra + "</dict>";
	}
	return rv + "</array>";
}

inline std::string infoPlist(const std::string& executable, const std::string& identifier, const std::string& body)
{
	return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>" + executable
		+ "</string><key>CFBundleIdentifier</key><string>" + identifier + "</string><key>CFBundlePackageType</key><string>BNDL</string>"
		+ body + "</dict></plist>\n";
}

inline std::string componentsDirectory() { return privateHome() + "/Library/Audio/Plug-Ins/Components"; }

inline std::string installComponent(const std::string& name, const FixtureComponent* components, size_t count, const std::string& directory = componentsDirectory())
{
	const std::string bundle = directory + "/" + name + ".component", staged = privateHome() + "/staged.component";
	makePath(directory);
	makePath(staged + "/Contents/MacOS");
	copyfile((fixtureDirectory() + "/fixture_audiounits").c_str(), (staged + "/Contents/MacOS/fixture").c_str(), nullptr, COPYFILE_DATA);
	chmod((staged + "/Contents/MacOS/fixture").c_str(), 0755);
	writeText(staged + "/Contents/Info.plist", infoPlist("fixture", "org.darlinghq.fixture." + std::to_string(std::hash<std::string>()(name)), componentList(components, count)));
	removefile(bundle.c_str(), nullptr, REMOVEFILE_RECURSIVE);
	if (rename(staged.c_str(), bundle.c_str()) != 0)
		perror("rename");
	return bundle;
}

inline void removeTree(const std::string& path) { removefile(path.c_str(), nullptr, REMOVEFILE_RECURSIVE); }
#endif
