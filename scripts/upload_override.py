Import("env")
import subprocess
import sys
import os

def upload_to_xiao(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    script_path = os.path.join(env.subst("$PROJECT_DIR"), "scripts", "upload_xiao.py")
    result = subprocess.run([sys.executable, script_path, build_dir])
    if result.returncode != 0:
        env.Exit(result.returncode)
    return 0

# Replace the actions of the 'upload' target directly so BeforeUpload is bypassed
upload_nodes = env.Alias("upload")
for node in upload_nodes:
    node.actions = [env.VerboseAction(upload_to_xiao, "Flashing XiaoWatch via UF2...")]
