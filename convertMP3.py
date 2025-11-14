from pydub import AudioSegment
from pydub.utils import which

AudioSegment.converter = "C:\\Program Files\\ffmpeg-7.0.2-essentials_build\\ffmpeg-7.0.2-essentials_build\\bin\\ffmpeg.exe"
AudioSegment.ffprobe = "C:\\Program Files\\ffmpeg-7.0.2-essentials_build\\ffmpeg-7.0.2-essentials_build\\bin\\ffprobe.exe"

# Input and output file paths
input_file = "input.mp3"
output_file = "002.mp3"

# Load the audio
audio = AudioSegment.from_file(input_file, format="mp3")

# Export with DFPlayer-compatible settings
audio.export(
    output_file,
    format="mp3",
    bitrate="128k",               # CBR 128 kbps
    parameters=["-ar", "44100"]   # 44.1 kHz sample rate
)

print("Conversion complete: saved as 002.mp3")
