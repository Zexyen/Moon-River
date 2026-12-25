// Moon River's own part of the launcher (affogato/launcher/src/app.cpp, GameApp): the Wii U textures (#134), the choice of
// icon and the title's logo, which draws itself once at the start
struct GameApp {
	static void bind(App& a, Rml::DataModelConstructor& c)
	{
		c.Bind("wiiu_note", &wiiu_note);
		c.Bind("wiiu_status", &wiiu_status);
		c.Bind("wiiu_switch", &wiiu_switch);
		c.Bind("wiiu_can_import", &wiiu_can_import);
		c.Bind("wiiu_remove", &wiiu_remove);
		c.Bind("icon_small", &icon_small);
		c.Bind("logo_src", &logo_src);
		auto on = [&](const char* event, auto f) {
			c.BindEventCallback(event, [&a, f](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { f(a); });
		};
		on("import_wiiu_file", [](App& a) { if (!a.runner.running() && a.built) a.browse("wiiu"); });
		on("import_wiiu_folder", [](App& a) { if (!a.runner.running() && a.built) a.browse("wiiu_folder"); });
		on("switch_wiiu_textures", [](App& a) {
			ini_set(graphics(a), "", "wiiu_textures", turned_on(a) ? "off" : "on");
			a.refresh_settings();
		});
		on("remove_wiiu_textures", [](App& a) {
			if (a.runner.running())
				return;
			ini_set(graphics(a), "", "wiiu_textures", "off");
			std::error_code ec;
			std::filesystem::remove_all(a.paths.build + "/cache/wiiu", ec);
			a.refresh_settings();
		});
	}

	static void refresh(App& a)
	{
		use_icon(a);
		const std::string dir = a.paths.build + "/cache/wiiu";
		const double used = folder_bytes(dir);
		const bool complete = file_exists(dir + "/complete"), on = turned_on(a);
		char note[320], status[96];
		if (complete && on)
		{
			std::snprintf(note, sizeof note, "Wii U textures in use: %.2f GB in build/cache/wiiu. Replaces the Switch version's ASTC 8x8 textures with the Wii U BC1/BC3 originals.", used / 1e9);
			std::snprintf(status, sizeof status, "In use (%.2f GB)", used / 1e9);
		}
		else if (complete)
		{
			std::snprintf(note, sizeof note, "Wii U textures turned off: %.2f GB kept in build/cache/wiiu. Turn them on to use them at the next start.", used / 1e9);
			std::snprintf(status, sizeof status, "Off, kept on disk (%.2f GB)", used / 1e9);
		}
		else
		{
			std::snprintf(note, sizeof note, "Optional: if you own the Wii U version of Bayonetta 2, import its BC1/BC3 textures (~1.2 GB) from a .wux/.wud image or extracted folder to replace Switch ASTC 8x8 textures.");
			std::snprintf(status, sizeof status, "%s", a.built ? "Not imported" : "Build the game first");
		}
		wiiu_note = note;
		wiiu_status = status;
		wiiu_can_import = a.built && !complete;
		wiiu_remove = used > 0;
		wiiu_switch = !complete ? "" : on ? "Turn off" : "Turn on";
		for (const char* v : {"wiiu_note", "wiiu_status", "wiiu_switch", "wiiu_can_import", "wiiu_remove"})
			a.model.DirtyVariable(v);
	}

	static const SDL_DialogFileFilter* filters(const std::string& what)
	{
		static const SDL_DialogFileFilter disc[] = {{"Wii U disc image (.wux, .wud)", "wux;wud"}, {"All files", "*"}};
		static const SDL_DialogFileFilter keys[] = {{"Wii U keys (keys.txt)", "txt"}, {"All files", "*"}};
		return what == "wiiu" ? disc : what == "wiiu_keys" ? keys : nullptr;
	}

	// a disc image needs its key: keys.txt beside it, in the game's folder or Cemu's, else asked for
	static bool picked(App& a, const std::string& what, const std::string& path)
	{
		if (what == "wiiu")
		{
			disc = path;
			const std::string keys = find_keys(a.paths, path);
			if (keys.empty())
				a.browse("wiiu_keys");
			else
				import(a, disc, keys);
		}
		else if (what == "wiiu_keys")
			import(a, disc, path);
		else if (what == "wiiu_folder")
			import(a, path, "");
		else
			return false;
		return true;
	}

	static bool tick(App& a)
	{
		const double SECONDS = 3.4;
		if (intro_done)
			return false;
		const double now = a.system->GetElapsedTime();
		if (intro_at < 0)
			intro_at = now;
		// not again when the game has just ended
		intro_done = a.returned_code >= 0 || a.play_only || a.screen != "title" || now - intro_at >= SECONDS;
		const Rml::String before = logo_src;
		char s[32];
		std::snprintf(s, sizeof s, "gen:intro?t=%.3f", now - intro_at);
		logo_src = intro_done ? "gen:intro" : s;
		a.model.DirtyVariable("logo_src");
		if (before != "gen:intro")
			Rml::ReleaseTexture(before, a.render.get());
		return !intro_done;
	}

private:
	static inline Rml::String wiiu_note, wiiu_status, wiiu_switch, icon_small, logo_src = "gen:intro";
	static inline bool wiiu_can_import = false, wiiu_remove = false, intro_done = false;
	static inline double intro_at = -1;
	static inline std::string disc;    // picked, waiting for its keys

	static std::string graphics(App& a) { return a.paths.config + "/graphics.ini"; }
	static bool turned_on(App& a) { return ini_get(graphics(a), "", "wiiu_textures", "on") == "on"; }

	static void use_icon(App& a)
	{
		const std::string name = ini_get(a.paths.config + "/launcher.ini", "", "icon", "river") == "ornate" ? "icon-ornate" : "icon";
		if (icon_small == "img/" + name + "-small.png")
			return;
		icon_small = "img/" + name + "-small.png";
		a.icon_file = a.paths.ui + "/img/" + name + ".png";
		a.model.DirtyVariable("icon_small");
#if SDL_VERSION_ATLEAST(3, 4, 0)
		if (SDL_Surface* icon = SDL_LoadPNG(a.icon_file.c_str()))
		{
			SDL_SetWindowIcon(a.window, icon);
			SDL_DestroySurface(icon);
		}
#endif
	}

	static std::string find_keys(const Paths& paths, const std::string& image)
	{
		namespace fs = std::filesystem;
		std::vector<fs::path> all{fs::path(image).parent_path() / "keys.txt", fs::path(paths.repo) / "keys.txt"};
		if (const char* home = std::getenv("HOME"))
			for (const char* at : {".local/share/Cemu/keys.txt", ".config/Cemu/keys.txt", "Downloads/keys.txt"})
				all.push_back(fs::path(home) / at);
		if (const char* app = std::getenv("APPDATA"))
			all.push_back(fs::path(app) / "Cemu/keys.txt");
		for (const fs::path& p : all)
			if (file_exists(p.string()))
				return p.string();
		return {};
	}

	static void import(App& a, const std::string& dump, const std::string& keys)
	{
		if (a.runner.running() || !a.built || dump.empty())
			return;
		ini_set(graphics(a), "", "wiiu_textures", "on");
		a.build_error.clear();
		std::vector<std::string> args{dump};
		if (!keys.empty())
			args.insert(args.end(), {"--keys", keys});
		if (a.runner.start(a.paths.repo, args, "wiiu-textures"))
			a.job = App::Job::textures;
		else
			a.build_error = start_error(a.paths.repo);
		a.go("build");
	}
};
