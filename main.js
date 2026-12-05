async function recognize(base64, lang, options) {
    const { config, utils } = options;
    const { run, cacheDir, pluginDir, osType } = utils;

    // pot 截图后把切好的图写在这里
    const image = `${cacheDir}/pot_screenshot_cut.png`;

    // 模型目录：tiny 更快，lite 更小
    let model = config && config.model ? config.model : "tiny";
    if (model !== "lite") {
        model = "tiny";
    }
    const modelDir = `${pluginDir}/models/${model}`;

    const args = ["-i", image, "-d", modelDir, "-l", lang];
    if (config && config.json === "json") {
        args.push("-j");
    }

    if (osType === "Windows_NT") {
        const result = await run(`${pluginDir}/bin/pot-ocr.exe`, args);
        if (result.status !== 0) {
            throw Error(result.stderr || "pot-ocr failed");
        }
        return result.stdout.trim();
    }

    // 解压后可能丢可执行位，顺手补一下
    const bin = `${pluginDir}/bin/pot-ocr`;
    const command = ["-c"];
    command.push(`chmod +x "${bin}" 2>/dev/null; exec "${bin}" ${args.map((a) => `"${a}"`).join(" ")}`);
    const result = await run("/bin/sh", command);
    if (result.status !== 0) {
        throw Error(result.stderr || "pot-ocr failed");
    }
    return result.stdout.trim();
}
