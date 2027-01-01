use std/log

# Convert a macOS dynamic wallpaper (.heic) into a KDE Plasma 6 day/night wallpaper.
#
# macOS stores the schedule in XMP `apple_desktop:h24` (base64 binary plist) with an
# `ap` key mapping the light/dark frame indexes. Plasma 6.5+ natively reads a folder:
#
#   <name>/
#     metadata.json            {"KPlugin": {"Id": "<name>", "Name": "<Name>"}}
#     contents/images/         light frame, named by resolution (e.g. 7680x4320.png)
#     contents/images_dark/    dark frame
#
# Usage:
#   nu converter.nu "City Anime.heic"                # -> out/City Anime/
#   nu converter.nu "City Anime.heic" --out ~/Wallpapers/KDE
def main [
  heic: path              # macOS dynamic wallpaper (.heic) to convert
  --out: path = "out"     # output folder for the finished wallpaper
  --name: string          # wallpaper name (KPlugin Id); defaults to the input stem
] {
  let helper = ($env.FILE_PWD | path join "lib" "dynamic_wallpaper.py")
  let heic = ($heic | path expand)

  # 1. Decode the macOS schedule (ap.l / ap.d frame indexes).
  let schedule = (^python3 $helper schedule $heic | from json)
  let light = ($schedule.appearance.light)
  let dark = ($schedule.appearance.dark)
  log info $"schedule: light frame index = ($light), dark frame index = ($dark)"

  # 2. Extract the two frames (open the HEIC once).
  let tmp = (mktemp -d | str trim)
  let frames = (^python3 $helper extract $heic $tmp $light $dark | from json)
  let light_frame = ($frames | where index == $light | first)
  let dark_frame = ($frames | where index == $dark | first)
  let res = $"($light_frame.width)x($light_frame.height)"

  # 3. Build the Plasma 6.5 folder layout.
  let name = ($name | default ($heic | path parse | get stem))
  let id = ($name | str downcase | str replace -a ' ' '-')
  let out = ($out | path join $name)
  mkdir $out
  { KPlugin: { Id: $id, Name: $name } } | to json | save --force ($out | path join "metadata.json")
  mkdir ($out | path join "contents" "images")
  mkdir ($out | path join "contents" "images_dark")
  cp $light_frame.path ($out | path join "contents" "images" $"($res).png")
  cp $dark_frame.path ($out | path join "contents" "images_dark" $"($res).png")

  # 4. Clean up the temp frames.
  rm -rf $tmp

  let final = ($out | path expand)
  log info $"done: ($final)"
  print $final
}
