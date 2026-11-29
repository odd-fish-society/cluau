// The extension's own logic, without an editor: `node test/extension.js`.
// `vscode` and the language client are stand-ins that record what the
// extension asks of them.

"use strict";
const assert = require("assert");
const Module = require("module");
const path = require("path");

const state = { folders: undefined, config: {}, errors: [], clients: [], startFails: false, providers: {} };

const vscode = {
	workspace: {
		get workspaceFolders() {
			return state.folders;
		},
		getConfiguration: () => ({ get: (key) => state.config[key] }),
		createFileSystemWatcher: () => ({ dispose() {} }),
		onDidChangeConfiguration: () => ({ dispose() {} }),
	},
	window: {
		createOutputChannel: () => ({ appendLine() {}, dispose() {} }),
		showErrorMessage: async (message) => {
			state.errors.push(message);
			return undefined;
		},
		get activeTextEditor() {
			return undefined;
		},
	},
	commands: { registerCommand: () => ({ dispose() {} }) },
	debug: {
		registerDebugConfigurationProvider: (type, provider) => {
			state.providers.configurations = provider;
			return { dispose() {} };
		},
		registerDebugAdapterDescriptorFactory: (type, factory) => {
			state.providers.adapters = factory;
			return { dispose() {} };
		},
	},
	env: { openExternal() {} },
	Uri: { parse: (text) => text },
	DebugAdapterExecutable: class {
		constructor(command, args, options) {
			Object.assign(this, { command, args, options });
		}
	},
};

class LanguageClient {
	constructor(id, name, servers) {
		this.servers = servers;
		this.disposed = false;
		this.state = 1;
		state.clients.push(this);
	}
	async start() {
		if (state.startFails) throw new Error("spawn cluau ENOENT");
	}
	async stop() {}
	async dispose() {
		this.disposed = true;
	}
}

const load = Module._load;
Module._load = function (request, ...rest) {
	if (request === "vscode") return vscode;
	if (request === "vscode-languageclient/node") return { LanguageClient, TransportKind: { stdio: 0 }, State: { Stopped: 1 } };
	return load.call(this, request, ...rest);
};
const extension = require(path.join(__dirname, "..", "src", "extension.js"));

async function main() {
	const root = path.resolve(path.sep, "work", "project");
	const folder = { uri: { fsPath: root } };

	// No folder open: a module path naming ${workspaceFolder} is left out,
	// not read as one at the file system's root. A start that fails lets
	// its client go.
	state.config = { modules: { "@game/a": "${workspaceFolder}/a.luau", "@game/b": path.resolve(path.sep, "abs", "b.luau") } };
	state.startFails = true;
	await extension.activate({ subscriptions: [] });
	const args = state.clients[0].servers.run.args;
	assert.ok(!args.some((a) => a.startsWith("@game/a=")), `a module under no folder: ${args.join(" ")}`);
	assert.ok(args.includes(`@game/b=${path.resolve(path.sep, "abs", "b.luau")}`));
	assert.ok(state.clients[0].disposed, "the client that did not start is disposed of");
	assert.strictEqual(state.errors.length, 1);

	// A relative program and cwd are the folder's; the cwd is the program's directory by default.
	const resolve = (config, f) => state.providers.configurations.resolveDebugConfigurationWithSubstitutedVariables(f, config);
	const relative = resolve({ type: "cluau", request: "launch", program: path.join("src", "main.cluau") }, folder);
	assert.strictEqual(relative.program, path.join(root, "src", "main.cluau"));
	assert.strictEqual(relative.cwd, path.join(root, "src"));
	const withCwd = resolve({ type: "cluau", request: "launch", program: "main.cluau", cwd: "tools" }, folder);
	assert.strictEqual(withCwd.program, path.join(root, "main.cluau"));
	assert.strictEqual(withCwd.cwd, path.join(root, "tools"));
	const absolute = path.join(root, "x", "t_test.cluau");
	const test = resolve({ type: "cluau", request: "launch", program: absolute }, undefined);
	assert.strictEqual(test.cwd, path.dirname(absolute));
	assert.strictEqual(test.test, true);
	// Relative with no folder to take it from: an error, no session.
	assert.strictEqual(resolve({ type: "cluau", request: "launch", program: "main.cluau" }, undefined), undefined);
	assert.strictEqual(state.errors.length, 2);

	// With a folder: ${workspaceFolder} is its path.
	state.folders = [folder];
	state.startFails = false;
	state.config = { modules: { "@game/a": "${workspaceFolder}/a.luau" } };
	await extension.deactivate();
	await extension.activate({ subscriptions: [] });
	assert.ok(state.clients[1].servers.run.args.includes(`@game/a=${path.join(root, "a.luau")}`));
	console.log("extension: ok");
}

main().catch((error) => {
	console.error(error);
	process.exit(1);
});
