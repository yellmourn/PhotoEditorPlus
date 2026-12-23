#!/usr/bin/env python3
# Builds resources/ai/names.bin, the words Clean Up Layers can name a layer with: for each word, where
# CLIP's text model puts it. At run time only the (smaller) picture half of CLIP is needed.
# Usage: python3 tools/ai/make_names.py <text_model.onnx> <tokenizer.json> > resources/ai/names.bin
# (both from https://huggingface.co/Xenova/clip-vit-base-patch32; needs numpy, onnxruntime, tokenizers)
import struct, sys
import numpy as np, onnxruntime as ort
from tokenizers import Tokenizer

WORDS = """
Person;Man;Woman;Child;Baby;Boy;Girl;Couple;Family;Group of people;Crowd;Face;Portrait;Hand;Hands;Eye;Eyes;Lips;Hair;Feet;Silhouette;
Dancer;Athlete;Runner;Cyclist;Skater;Surfer;Swimmer;Climber;Musician;Singer;Guitarist;Chef;Doctor;Astronaut;Soldier;Police officer;Firefighter;
Bride;Groom;Businessman;Businesswoman;Student;Superhero;Pirate;Knight;Wizard;Witch;Princess;Clown;Santa Claus;Angel;Skeleton;Skull;Robot;Alien;
Monster;Zombie;Ghost;Dragon;Unicorn;Mermaid;Fairy;Cartoon character;Mascot;Statue;Mannequin;Doll;Teddy bear;Toy;Toy car;Puppet;Mask;
Dog;Puppy;Cat;Kitten;Horse;Cow;Pig;Sheep;Goat;Donkey;Rabbit;Hamster;Mouse;Squirrel;Fox;Wolf;Bear;Polar bear;Panda;Lion;Tiger;Leopard;Elephant;
Giraffe;Zebra;Hippo;Rhino;Monkey;Gorilla;Kangaroo;Koala;Camel;Deer;Moose;Hedgehog;Raccoon;Bat;Bird;Parrot;Eagle;Owl;Crow;Pigeon;Seagull;Swan;
Duck;Goose;Chicken;Rooster;Turkey;Flamingo;Peacock;Penguin;Hummingbird;Snake;Lizard;Turtle;Crocodile;Frog;Dinosaur;Fish;Goldfish;Shark;Whale;
Dolphin;Octopus;Jellyfish;Crab;Lobster;Seahorse;Starfish;Seashell;Butterfly;Bee;Ladybug;Spider;Dragonfly;Beetle;Ant;Snail;Feather;Paw print;
Flower;Flowers;Rose;Tulip;Sunflower;Daisy;Lily;Orchid;Lavender;Cherry blossoms;Bouquet;Wreath;Leaf;Leaves;Autumn leaves;Palm leaf;Fern;Ivy;
Plant;Potted plant;Cactus;Tree;Pine tree;Palm tree;Christmas tree;Bush;Grass;Moss;Mushroom;Branch;Log;Bamboo;Forest;Garden;Meadow;Field;Farm;
Landscape;Mountain;Mountains;Hill;Valley;Canyon;Cliff;Cave;Volcano;Desert;Sand;Beach;Sea;Ocean;Waves;Island;Lake;River;Waterfall;Water;
Water drops;Splash;Bubbles;Ice;Iceberg;Snow;Snowflake;Snowman;Rain;Rainbow;Lightning;Fire;Flames;Smoke;Fog;Clouds;Cloud;Sky;Blue sky;Night sky;
Stars;Sun;Sunset;Sunrise;Moon;Planet;Earth;Galaxy;Aurora;Fireworks;Explosion;Sparks;Sparkles;Confetti;Dust;Shadow;Reflection;Light rays;Lens flare;
Bokeh lights;Glow;Rock;Rocks;Stone;Pebbles;Crystal;Diamond;Gold;Wood;Metal;Marble;Brick wall;Concrete;Paper;Crumpled paper;Fabric;Leather;Lace;
Rust;Glass;Broken glass;Grunge texture;Watercolor stain;Paint splatter;Brush stroke;Ink blot;Scribble;Sketch;Drawing;Painting;Oil painting;
Illustration;Poster;Photo;Old photo;Black and white photo;Collage;Pattern;Stripes;Polka dots;Checkerboard;Grid;Gradient;Abstract shapes;Texture;
Floral pattern;Mandala;Geometric pattern;Halftone dots;Noise;Map;Globe;Chart;Diagram;Blueprint;Barcode;QR code;Screenshot;Website;App screen;
Text;Handwriting;Signature;Letter;Number;Logo;Icon;Badge;Stamp;Sticker;Ribbon;Banner;Label;Speech bubble;Arrow;Button;Frame;Picture frame;Border;
Circle;Square;Triangle;Star;Heart;Cross;Spiral;Line;Crown;Shield;Flag;Anchor;Key;Lock;Compass;Magnifying glass;Light bulb;Candle;Lantern;Lamp;
Chandelier;Street light;Torch;Balloon;Balloons;Hot air balloon;Gift;Gift box;Party hat;Bow;Ornament;Bell;Pumpkin;Easter egg;Trophy;Medal;Coin;
Money;Banknotes;Wallet;Credit card;Ticket;Dice;Playing cards;Chess piece;Puzzle;Balls;Ball;Football;Soccer ball;Basketball;Baseball;Tennis ball;
Tennis racket;Golf club;Skateboard;Surfboard;Skis;Snowboard;Bicycle;Motorcycle;Scooter;Car;Sports car;Vintage car;Truck;Van;Bus;Taxi;Tractor;
Race car;Train;Tram;Airplane;Helicopter;Drone;Rocket;Space shuttle;Satellite;UFO;Boat;Sailboat;Ship;Canoe;Submarine;Wheel;Tire;Engine;Gears;Road;
Highway;Street;Bridge;Railway;Tunnel;Traffic light;Road sign;Fence;Gate;Door;Window;Curtain;Stairs;Balcony;Roof;Chimney;Wall;Floor;Ceiling;
House;Cottage;Cabin;Barn;Castle;Church;Mosque;Temple;Tower;Lighthouse;Windmill;Skyscraper;City skyline;City at night;Building;Factory;Shop;
Restaurant;Office;Classroom;Library;Museum;Stadium;Stage;Playground;Ruins;Pyramid;Tent;Bench;Fountain;Swimming pool;Park;Interior;Living room;
Bedroom;Kitchen;Bathroom;Chair;Armchair;Sofa;Stool;Table;Desk;Bed;Pillow;Blanket;Shelf;Bookshelf;Cabinet;Mirror;Clock;Wristwatch;Vase;Basket;Box;
Cardboard box;Wooden crate;Barrel;Bucket;Bag;Handbag;Backpack;Suitcase;Shopping bag;Umbrella;Shirt;T-shirt;Dress;Jacket;Coat;Suit;Trousers;Jeans;
Skirt;Shorts;Shoes;Sneakers;Boots;High heels;Socks;Hat;Cap;Cowboy hat;Helmet;Glasses;Sunglasses;Scarf;Gloves;Tie;Belt;Ring;Necklace;Earrings;
Bracelet;Jewelry;Perfume bottle;Lipstick;Makeup;Comb;Toothbrush;Soap;Towel;Book;Open book;Notebook;Newspaper;Magazine;Envelope;Postcard;Pencil;Pen;
Crayons;Paintbrush;Paint;Scissors;Ruler;Tape;Paper clip;Pushpin;Sticky note;Camera;Film strip;Vintage camera;Tripod;Phone;Smartphone;Tablet;Laptop;
Computer;Keyboard;Computer mouse;Monitor;Television;Radio;Speaker;Headphones;Microphone;Game controller;Vinyl record;Cassette tape;Guitar;Piano;
Violin;Drum;Trumpet;Saxophone;Musical notes;Battery;Cable;Circuit board;Hammer;Screwdriver;Wrench;Saw;Axe;Drill;Tools;Nails;Rope;Chain;Knife;
Sword;Gun;Bow and arrow;Bomb;Syringe;Pills;Stethoscope;Test tube;Microscope;Telescope;Plate;Bowl;Cup;Coffee cup;Coffee;Coffee beans;Mug;Teapot;Tea;
Glass of water;Wine glass;Wine bottle;Beer;Cocktail;Bottle;Water bottle;Soda can;Jar;Spoon;Fork;Cutlery;Pan;Pot;Food;Breakfast;Bread;Croissant;
Sandwich;Burger;Hot dog;Pizza;French fries;Pasta;Noodles;Rice;Sushi;Soup;Salad;Steak;Meat;Bacon;Sausage;Egg;Fried egg;Cheese;Cake;Birthday cake;
Cupcake;Cookies;Donut;Chocolate;Candy;Lollipop;Ice cream;Pancakes;Pie;Popcorn;Honey;Fruit;Apple;Orange;Lemon;Lime;Banana;Grapes;Strawberry;
Strawberries;Blueberries;Raspberries;Cherries;Peach;Pear;Pineapple;Mango;Watermelon;Kiwi;Coconut;Avocado;Vegetables;Tomato;Carrot;Potato;Onion;
Garlic;Pepper;Chili pepper;Corn;Cucumber;Broccoli;Lettuce;Cabbage;Eggplant;Peas;Olives;Nuts;Spices;Herbs;
Wings;Horns;Tail;Fur;Eyebrows;Beard;Mustache;Tattoo;Bandage;Footprints;Handprint;Fingerprint;Cobweb;Bones;Tombstone;Coffin;Cauldron;Broom;Magic wand;
Treasure chest;Scroll;Hourglass;Quill;Throne;Carriage;Wagon;Saddle;Horseshoe;Hay;Scarecrow;Birdhouse;Nest;Beehive;Aquarium;Cage;Leash;Dog bowl
"""

words = [w.strip() for w in WORDS.replace("\n", "").split(";") if w.strip()]
assert len(set(words)) == len(words), sorted(w for w in words if words.count(w) > 1)
tok = Tokenizer.from_file(sys.argv[2])
model = ort.InferenceSession(sys.argv[1], providers=["CPUExecutionProvider"])
FORMS = ["a photo of {}", "{} on a plain background", "a cut-out picture of {}"]
total = 0
for form in FORMS:
    ids = [tok.encode(form.format(w.lower())).ids for w in words]
    n = max(map(len, ids))
    ids = np.array([i + [49407] * (n - len(i)) for i in ids], np.int64)
    feed = {"input_ids": ids}
    if any(i.name == "attention_mask" for i in model.get_inputs()):
        feed["attention_mask"] = np.ones_like(ids)
    e = np.concatenate([model.run(["text_embeds"], {k: v[i:i + 64] for k, v in feed.items()})[0] for i in range(0, len(ids), 64)])
    total = total + e / np.linalg.norm(e, axis=1, keepdims=True)
total /= np.linalg.norm(total, axis=1, keepdims=True)
out = sys.stdout.buffer
out.write(b"PEPN" + struct.pack("<II", len(words), total.shape[1]))
for w, row in zip(words, total):
    b = w.encode()
    out.write(bytes([len(b)]) + b + np.round(row / np.abs(row).max() * 127).astype(np.int8).tobytes())
print(len(words), "names", file=sys.stderr)
